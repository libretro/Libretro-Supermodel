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
 * TMS32025.c
 *
 * Texas Instruments TMS320C25. See TMS32025.h.
 *
 * Based on original work by Tony La Porta in MAME. Portions Copyright (c) Tony La
 * Porta, used under the BSD 3-Clause License.
 *
 * The chip has RAM in three blocks: B2 at 60-7F and B1 at 300-3FF of the data
 * space, and B0, which is at 200-2FF of it or, with CNF set, at FF00-FFFF of the
 * program space.
 *
 * As in MAME: the cycles are those of a program in the chip's memory, HOLD is not
 * looked at, and *BR0+ adds the sum with the carry going right to what was there.
 */

#include <stddef.h>
#include <string.h>

#include <retro_inline.h>
#include <retro_miscellaneous.h>

#include "OSD/Logger.h"
#include "TMS32025.h"
#include "TMS32025Jit.h"

#define CLK TMS32025_CLOCKS

#define OV    (c->st0 & OV_FLAG)
#define OVM   (c->st0 & OVM_FLAG)
#define INTM  (c->st0 & INTM_FLAG)
#define ARP   ((c->st0 & ARP_REG) >> 13)
#define DP    ((UINT32)(c->st0 & DP_REG) << 7)
#define CNF   (c->st1 & CNF_FLAG)
#define TC    (c->st1 & TC_FLAG)
#define SXM   (c->st1 & SXM_FLAG)
#define CARRY (c->st1 & C_FLAG)

#define OP_L  (c->opcode & 0xFF)
#define OP_H  (c->opcode >> 8)

#define LO16(value)          ((UINT16)(value))
#define HI16(value)          ((UINT16)((value) >> 16))
#define SET_LO16(lhs, value) ((lhs) = ((lhs) & 0xFFFF0000) | (UINT16)(value))
#define SET_HI16(lhs, value) ((lhs) = ((lhs) & 0x0000FFFF) | ((UINT32)(UINT16)(value) << 16))
#define SEXT16(value)        ((UINT32)(INT32)(INT16)(UINT16)(value))

struct opcode
{
   UINT8 clocks;
   void (*function)(tms32025_t *c);
};

/******************************************************************************
 The Timer's Time
******************************************************************************/

/* The timer counts every cycle, but only has to be right where something looks at it. It is at the time when icount
 * was timed, and the instructions go on by themselves until icount is down to limit. */

/* Clocks until it ends, from the time it is at */
#define TIMER_LEFT(c) (CLK - (c)->timer_clocks + CLK * (c)->tim)

/* Brings it to icount. It must not have ended before. */
static INLINE void sync_timer(tms32025_t *c)
{
   const int clocks = c->timer_clocks + (c->timed - c->icount);

   c->tim          = (UINT16)(c->tim - clocks / CLK);
   c->timer_clocks = (UINT8)(clocks % CLK);
   c->timed        = c->icount;
}

/* To be done when it was changed */
static INLINE void set_limit(tms32025_t *c)
{
   c->limit = MAX(0, c->timed - TIMER_LEFT(c));
}

/******************************************************************************
 Memory
******************************************************************************/

static INLINE UINT32 read_program(tms32025_t *c, UINT32 addr)
{
   const UINT16 *page;

   addr &= 0xFFFF;
   if (addr >= 0xFF00 && CNF)
      return c->b0[addr & 0xFF];
   page = c->program[addr >> TMS32025_PAGE_SHIFT];
   if (page)
      return page[addr & TMS32025_PAGE_MASK];
   return c->bus->read_program(c->bus->object, addr);
}

static void write_program(tms32025_t *c, UINT32 addr, UINT32 value)
{
   if (addr >= 0xFF00 && CNF)
      c->b0[addr & 0xFF] = (UINT16)value;
   else
   {
      c->bus->write_program(c->bus->object, addr, value);
      tms32025_program_written(c, addr);
   }
   c->changed = 1;
}

static UINT32 read_chip(tms32025_t *c, UINT32 addr)
{
   if (addr >= 0x200)
      return CNF ? 0 : c->b0[addr & 0xFF];
   if (addr >= 0x60 && addr < 0x80)
      return c->b2[addr & 0x1F];
   switch (addr)
   {
      case 0: return c->drr;
      case 1: return c->dxr;
      case 2: c->changed = 1; sync_timer(c); return c->tim;
      case 3: return c->prd;
      case 4: return c->imr;
      case 5: return c->greg;
   }
   return c->bus->read_data(c->bus->object, addr);
}

static INLINE UINT32 read_data(tms32025_t *c, UINT32 addr)
{
   const UINT16 *page;

   addr &= 0xFFFF;
   if (addr < 0x400)
   {
      if (addr >= 0x300)
         return c->b1[addr & 0xFF];
      if (addr >= 0x200 && !CNF)
         return c->b0[addr & 0xFF];
      if (addr - 0x60 < 0x20)
         return c->b2[addr & 0x1F];
      return read_chip(c, addr);
   }
   page = c->read_page[addr >> TMS32025_PAGE_SHIFT];
   if (page)
      return page[addr & TMS32025_PAGE_MASK];
   return c->bus->read_data(c->bus->object, addr);
}

static INLINE void write_word(tms32025_t *c, UINT16 *word, UINT32 value)
{
   c->changed |= *word != (UINT16)value;
   *word       = (UINT16)value;
}

static void write_chip(tms32025_t *c, UINT32 addr, UINT32 value)
{
   if (addr >= 0x200)
   {
      if (!CNF)
         write_word(c, &c->b0[addr & 0xFF], value);
      return;
   }
   if (addr >= 0x60 && addr < 0x80)
   {
      write_word(c, &c->b2[addr & 0x1F], value);
      return;
   }
   c->changed = 1;
   switch (addr)
   {
      case 0:
         c->drr = (UINT16)value;
         return;
      case 1:
         c->dxr = (UINT16)value;
         if (c->st1 & TXM_FLAG)
         {
            if (c->st1 & FSM_FLAG)
               c->awaits_frame = 1;
            else
               c->ifr |= 1 << TMS32025_XINT;
         }
         return;
      case 2:
         sync_timer(c);
         c->tim = (UINT16)value;
         set_limit(c);
         return;
      case 3:
         c->prd = (UINT16)value;
         return;
      case 4:
         c->imr = (UINT16)value;
         return;
      case 5:
         c->greg = (UINT16)value;
         return;
   }
   c->bus->write_data(c->bus->object, addr, value);
}

static INLINE void write_data(tms32025_t *c, UINT32 addr, UINT32 value)
{
   UINT16 *page;

   addr &= 0xFFFF;
   if (addr < 0x400)
   {
      if (addr >= 0x300)
         write_word(c, &c->b1[addr & 0xFF], value);
      else if (addr >= 0x200 && !CNF)
         write_word(c, &c->b0[addr & 0xFF], value);
      else if (addr - 0x60 < 0x20)
         write_word(c, &c->b2[addr & 0x1F], value);
      else
         write_chip(c, addr, value);
      return;
   }
   page = c->bus->data[addr >> TMS32025_PAGE_SHIFT];
   if (page)
   {
      write_word(c, &page[addr & TMS32025_PAGE_MASK], value);
#ifdef TMS32025_JIT
      if (c->jit)
         tms32025_jit_data_written(c, addr);
#endif
   }
   else
   {
      c->changed = 1;
      c->bus->write_data(c->bus->object, addr, value & 0xFFFF);
   }
}

/******************************************************************************
 Status, Addresses and Operands
******************************************************************************/

#define clear0(c, flag) ((c)->st0 = (UINT16)(((c)->st0 & ~(flag)) | ST0_ONES))
#define set0(c, flag)   ((c)->st0 = (UINT16)((c)->st0 | (flag) | ST0_ONES))
#define clear1(c, flag) ((c)->st1 = (UINT16)(((c)->st1 & ~(flag)) | ST1_ONES))
#define set1(c, flag)   ((c)->st1 = (UINT16)((c)->st1 | (flag) | ST1_ONES))
#define set_dp(c, page) ((c)->st0 = (UINT16)(((c)->st0 & ~DP_REG) | ((page) & DP_REG) | ST0_ONES))
#define set_pm(c, mode) ((c)->st1 = (UINT16)(((c)->st1 & ~PM_REG) | ((mode) & PM_REG) | ST1_ONES))

/* As addresses of an FFT go: carries go to the right */
static UINT16 add_reversed(UINT32 a, UINT32 b)
{
   UINT32 result = 0;
   UINT32 carry  = 0;
   int i;

   for (i = 0; i < 16; i++)
   {
      const UINT32 sum = ((a >> 15) & 1) + ((b >> 15) & 1) + carry;
      result = result << 1 | (sum & 1);
      carry  = sum >> 1;
      a    <<= 1;
      b    <<= 1;
   }
   return (UINT16)result;
}

/* What an instruction with an indirect address does to the register of it */
static INLINE void modify_ar(tms32025_t *c, bool set_arp)
{
   UINT16 *ar = &c->ar[ARP];

   switch (c->opcode & 0x70)
   {
      case 0x10:
         (*ar)--;
         break;
      case 0x20:
         (*ar)++;
         break;
      case 0x40:
         *ar = add_reversed(*ar, (UINT16)-c->ar[0]);
         break;
      case 0x50:
         *ar = (UINT16)(*ar - c->ar[0]);
         break;
      case 0x60:
         *ar = (UINT16)(*ar + c->ar[0]);
         break;
      case 0x70:
         *ar = (UINT16)(*ar + add_reversed(*ar, c->ar[0]));
         break;
   }
   if (set_arp && (c->opcode & 8))
   {
      c->st1 = (UINT16)((c->st1 & ~ARB_REG) | (c->st0 & ARP_REG) | ST1_ONES);
      c->st0 = (UINT16)((c->st0 & ~ARP_REG) | ((c->opcode & 7) << 13) | ST0_ONES);
   }
}

static INLINE void add_carry(tms32025_t *c)
{
   c->st1 = (UINT16)((c->st1 & ~C_FLAG) | (c->old_acc > c->acc ? C_FLAG : 0) | ST1_ONES);
}

static INLINE void sub_carry(tms32025_t *c)
{
   c->st1 = (UINT16)((c->st1 & ~C_FLAG) | (c->old_acc < c->acc ? 0 : C_FLAG) | ST1_ONES);
}

static INLINE void overflow(tms32025_t *c)
{
   set0(c, OV_FLAG);
   if (OVM)
      c->acc = c->old_acc & 0x80000000 ? 0x80000000 : 0x7FFFFFFF;
}

static INLINE void add_overflow(tms32025_t *c, UINT32 value)
{
   if ((c->acc ^ value) & (c->old_acc ^ c->acc) & 0x80000000)
      overflow(c);
}

static INLINE void sub_overflow(tms32025_t *c, UINT32 value)
{
   if ((c->old_acc ^ value) & (c->old_acc ^ c->acc) & 0x80000000)
      overflow(c);
}

static UINT16 pop_stack(tms32025_t *c)
{
   const UINT16 value = c->stack[7];
   unsigned i;
   for (i = 7; i; i--)
      c->stack[i] = c->stack[i - 1];
   return value;
}

static void push_stack(tms32025_t *c, UINT32 value)
{
   unsigned i;
   for (i = 0; i < 7; i++)
      c->stack[i] = c->stack[i + 1];
   c->stack[7] = (UINT16)value;
}

static INLINE void shift_product(tms32025_t *c)
{
   switch (c->st1 & PM_REG)
   {
      case 0:
         c->alu = c->p;
         break;
      case 1:
         c->alu = c->p << 1;
         break;
      case 2:
         c->alu = c->p << 4;
         break;
      case 3:
         c->alu = c->p >> 6 | (c->p & 0x80000000 ? 0xFC000000 : 0);
         break;
   }
}

static INLINE void read_operand(tms32025_t *c, unsigned shift, unsigned has_sign, bool set_arp)
{
   const bool indirect = (c->opcode & 0x80) != 0;

   c->address  = indirect ? c->ar[ARP] : DP | (c->opcode & 0x7F);
   c->external = c->address >= 0x800;
   c->alu      = read_data(c, c->address);
   if (has_sign)
      c->alu = SEXT16(c->alu);
   c->alu <<= shift;
   if (indirect)
      modify_ar(c, set_arp);
}

static INLINE void write_operand(tms32025_t *c, UINT32 value)
{
   c->external = c->address >= 0x800;
   if (c->opcode & 0x80)
   {
      write_data(c, c->ar[ARP], value);
      modify_ar(c, true);
   }
   else
      write_data(c, DP | (c->opcode & 0x7F), value);
}

/* A status register is written to page 0, and ARP stays */
static void write_status(tms32025_t *c, UINT32 value)
{
   const bool indirect = (c->opcode & 0x80) != 0;

   c->address  = indirect ? c->ar[ARP] : (UINT32)(c->opcode & 0x7F);
   c->external = c->address >= 0x800;
   if (indirect)
   {
      c->opcode &= 0xFFF7;
      modify_ar(c, true);
   }
   write_data(c, c->address, value);
}

/******************************************************************************
 Instructions
******************************************************************************/

/* Those of two bytes where there is none, or that can't be repeated */
static void op_wrong(tms32025_t *c)
{
   ErrorLog("TMS32025: %04X is no instruction (PC = %04X).", c->opcode, c->ppc);
   sync_timer(c);
   c->dead   = 1;
   c->icount = 0;
}

static void op_illegal(tms32025_t *c)
{
   DebugLog("TMS32025:  PC = %04x,  Illegal opcode = %04x\n", (c->pc-1) & 0xffff, c->opcode);
}

static void op_abst(tms32025_t *c)
{
   if ((INT32)(c->acc) < 0) {
      c->acc = 0u - c->acc;
      if (c->acc == 0x80000000) {
         set0(c, OV_FLAG);
         if (OVM) c->acc--;
      }
   }
   clear1(c, C_FLAG);
}

static void op_add(tms32025_t *c)
{
   c->old_acc = c->acc;
   read_operand(c, (OP_H & 0xf), SXM, true);
   c->acc += c->alu;
   add_overflow(c, c->alu);
   add_carry(c);
}

static void op_addc(tms32025_t *c)
{
   c->old_acc = c->acc;
   read_operand(c, 0, 0, true);
   if (CARRY) c->acc++;
   c->acc += c->alu;
   add_overflow(c, c->alu);
   if (c->acc == c->old_acc) {}
   else add_carry(c);
}

static void op_addh(tms32025_t *c)
{
   c->old_acc = c->acc;
   read_operand(c, 0, 0, true);
   SET_HI16(c->acc, HI16(c->acc) + LO16(c->alu));
   if ((UINT16)(HI16(c->old_acc)) > (UINT16)(HI16(c->acc))) {
      set1(c, C_FLAG);
   }
   if ((INT16)((HI16(c->acc) ^ LO16(c->alu)) & (HI16(c->old_acc) ^ HI16(c->acc))) < 0) {
      set0(c, OV_FLAG);
      if (OVM) SET_HI16(c->acc, ((INT16)(HI16(c->old_acc)) < 0) ? 0x8000 : 0x7fff);
   }
}

static void op_addk(tms32025_t *c)
{
   c->old_acc = c->acc;
   c->alu = OP_L;
   c->acc += c->alu;
   add_overflow(c, c->alu);
   add_carry(c);
}

static void op_adds(tms32025_t *c)
{
   c->old_acc = c->acc;
   read_operand(c, 0, 0, true);
   c->acc += c->alu;
   add_overflow(c, c->alu);
   add_carry(c);
}

static void op_addt(tms32025_t *c)
{
   c->old_acc = c->acc;
   read_operand(c, (c->t & 0xf), SXM, true);
   c->acc += c->alu;
   add_overflow(c, c->alu);
   add_carry(c);
}

static void op_adlk(tms32025_t *c)
{
   c->old_acc = c->acc;
   if (SXM) c->alu = SEXT16(read_program(c, c->pc));
   else     c->alu = (UINT16)read_program(c, c->pc);
   c->pc++;
   c->alu <<= (OP_H & 0xf);
   c->acc += c->alu;
   add_overflow(c, c->alu);
   add_carry(c);
}

static void op_adrk(tms32025_t *c)
{
   c->ar[ARP] += OP_L;
}

static void op_and(tms32025_t *c)
{
   read_operand(c, 0, 0, true);
   c->acc &= c->alu;
}

static void op_andk(tms32025_t *c)
{
   c->old_acc = c->acc;
   c->alu = (UINT16)read_program(c, c->pc);
   c->pc++;
   c->alu <<= (OP_H & 0xf);
   c->acc &= c->alu;
}

static void op_apac(tms32025_t *c)
{
   c->old_acc = c->acc;
   shift_product(c);
   c->acc += c->alu;
   add_overflow(c, c->alu);
   add_carry(c);
}

static void op_br(tms32025_t *c)
{
   c->pc = read_program(c, c->pc);
   modify_ar(c, true);
}

static void op_bacc(tms32025_t *c)
{
   c->pc = LO16(c->acc);
}

static void op_banz(tms32025_t *c)
{
   if (c->ar[ARP]) c->pc = read_program(c, c->pc);
   else c->pc++;
   modify_ar(c, true);
}

static void op_bbnz(tms32025_t *c)
{
   if (TC) c->pc = read_program(c, c->pc);
   else c->pc++;
   modify_ar(c, true);
}

static void op_bbz(tms32025_t *c)
{
   if (TC == 0) c->pc = read_program(c, c->pc);
   else c->pc++;
   modify_ar(c, true);
}

static void op_bc(tms32025_t *c)
{
   if (CARRY) c->pc = read_program(c, c->pc);
   else c->pc++;
   modify_ar(c, true);
}

static void op_bgez(tms32025_t *c)
{
   if ((INT32)(c->acc) >= 0) c->pc = read_program(c, c->pc);
   else c->pc++;
   modify_ar(c, true);
}

static void op_bgz(tms32025_t *c)
{
   if ((INT32)(c->acc) > 0) c->pc = read_program(c, c->pc);
   else c->pc++;
   modify_ar(c, true);
}

static void op_bioz(tms32025_t *c)
{
   if (c->bus->bio(c->bus->object)) c->pc = read_program(c, c->pc);
   else c->pc++;
   modify_ar(c, true);
}

static void op_bit(tms32025_t *c)
{
   read_operand(c, 0, 0, true);
   if (c->alu & (0x8000 >> (OP_H & 0xf))) set1(c, TC_FLAG);
   else clear1(c, TC_FLAG);
}

static void op_bitt(tms32025_t *c)
{
   read_operand(c, 0, 0, true);
   if (c->alu & (0x8000 >> (c->t & 0xf))) set1(c, TC_FLAG);
   else clear1(c, TC_FLAG);
}

static void op_blez(tms32025_t *c)
{
   if ((INT32)(c->acc) <= 0) c->pc = read_program(c, c->pc);
   else c->pc++;
   modify_ar(c, true);
}

static void op_blkd(tms32025_t *c)
{                                       if (c->repeat) {
      c->pfc = read_program(c, c->pc);
      c->pc++;
   }
   c->alu = read_data(c, c->pfc);
   write_operand(c, LO16(c->alu));
   c->pfc++;
   c->cycles += (1*CLK);
}

static void op_blkp(tms32025_t *c)
{                                       if (c->repeat) {
      c->pfc = read_program(c, c->pc);
      c->pc++;
   }
   c->alu = read_program(c, c->pfc);
   write_operand(c, LO16(c->alu));
   c->pfc++;
   c->cycles += (2*CLK);
}

static void op_blz(tms32025_t *c)
{
   if ((INT32)(c->acc) < 0) c->pc = read_program(c, c->pc);
   else c->pc++;
   modify_ar(c, true);
}

static void op_bnc(tms32025_t *c)
{
   if (CARRY == 0) c->pc = read_program(c, c->pc);
   else c->pc++;
   modify_ar(c, true);
}

static void op_bnv(tms32025_t *c)
{
   if (OV == 0) c->pc = read_program(c, c->pc);
   else {
      c->pc++;
      clear0(c, OV_FLAG);
   }
   modify_ar(c, true);
}

static void op_bnz(tms32025_t *c)
{
   if (c->acc != 0) c->pc = read_program(c, c->pc);
   else c->pc++;
   modify_ar(c, true);
}

static void op_bv(tms32025_t *c)
{
   if (OV) {
      c->pc = read_program(c, c->pc);
      clear0(c, OV_FLAG);
   }
   else c->pc++;
   modify_ar(c, true);
}

static void op_bz(tms32025_t *c)
{
   if (c->acc == 0) c->pc = read_program(c, c->pc);
   else c->pc++;
   modify_ar(c, true);
}

static void op_cala(tms32025_t *c)
{
   push_stack(c, c->pc);
   c->pc = LO16(c->acc);
}

static void op_call(tms32025_t *c)
{
   c->pc++;
   push_stack(c, c->pc);
   c->pc = read_program(c, (UINT16)(c->pc - 1));
   modify_ar(c, true);
}

static void op_cmpl(tms32025_t *c)
{
   c->acc = (~c->acc);
}

static void op_cmpr(tms32025_t *c)
{
   switch (OP_L & 3)
   {
      case 0:
         if ((UINT16)(c->ar[ARP]) == (UINT16)(c->ar[0])) set1(c, TC_FLAG);
         else clear1(c, TC_FLAG);
         break;
      case 1:
         if ((UINT16)(c->ar[ARP]) <  (UINT16)(c->ar[0])) set1(c, TC_FLAG);
         else clear1(c, TC_FLAG);
         break;
      case 2:
         if ((UINT16)(c->ar[ARP])  > (UINT16)(c->ar[0])) set1(c, TC_FLAG);
         else clear1(c, TC_FLAG);
         break;
      case 3:
         if ((UINT16)(c->ar[ARP]) != (UINT16)(c->ar[0])) set1(c, TC_FLAG);
         else clear1(c, TC_FLAG);
         break;
   }
}

static void op_cnfd(tms32025_t *c)  {
   if(c->st1 & CNF_FLAG) {
      clear1(c, CNF_FLAG);
   }
}

static void op_cnfp(tms32025_t *c)  {
   if(!(c->st1 & CNF_FLAG)) {
      set1(c, CNF_FLAG);
   }
}

/* This is of the TMS32020 */
static void op_conf(tms32025_t *c)
{
   (void)c;
}

static void op_dint(tms32025_t *c)
{
   set0(c, INTM_FLAG);
}

static void op_dmov(tms32025_t *c)  {
   read_operand(c, 0, 0, true);
   write_data(c, (UINT16)(c->address + 1), LO16(c->alu));
}

static void op_eint(tms32025_t *c)
{
   clear0(c, INTM_FLAG);
}

static void op_fort(tms32025_t *c)
{
   if (OP_L & 1) set1(c, FO_FLAG);
   else clear1(c, FO_FLAG);
}

static void op_idle(tms32025_t *c)
{
   clear0(c, INTM_FLAG);
   c->idle  = true;
   c->limit = 0x7FFFFFFF;           /* the end of run_until_limit() */
}

static void op_in(tms32025_t *c)
{
   if (c->bus->steady && !c->bus->steady(c->bus->object, OP_H & 0xf))
      c->changed = 1;
   SET_LO16(c->alu, c->bus->read_io(c->bus->object, OP_H & 0xf));
   write_operand(c, LO16(c->alu));
}

static void op_lac(tms32025_t *c)
{
   read_operand(c, (OP_H & 0xf), SXM, true);
   c->acc = c->alu;
}

static void op_lack(tms32025_t *c)
{
   c->acc = OP_L;
}

static void op_lact(tms32025_t *c)
{
   read_operand(c, (c->t & 0xf), SXM, true);
   c->acc = c->alu;
}

static void op_lalk(tms32025_t *c)
{
   if (SXM) c->alu = SEXT16(read_program(c, c->pc));
   else     c->alu = (UINT16)read_program(c, c->pc);
   c->pc++;
   c->alu <<= (OP_H & 0xf);
   c->acc = c->alu;
}

static void op_lar(tms32025_t *c)
{
   read_operand(c, 0, 0, true);
   c->ar[OP_H & 7] = LO16(c->alu);
}

static void op_lark(tms32025_t *c)
{
   c->ar[OP_H & 7] = (UINT16)(OP_L);
}

static void op_ldp(tms32025_t *c)
{
   read_operand(c, 0, 0, true);
   set_dp(c, c->alu & 0x1ff);
}

static void op_ldpk(tms32025_t *c)
{
   set_dp(c, c->opcode & 0x1ff);
}

static void op_lph(tms32025_t *c)
{
   read_operand(c, 0, 0, true);
   SET_HI16(c->p, LO16(c->alu));
}

static void op_lrlk(tms32025_t *c)
{
   c->alu = (UINT16)read_program(c, c->pc);
   c->pc++;
   c->ar[OP_H & 7] = LO16(c->alu);
}

static void op_lst(tms32025_t *c)
{
   read_operand(c, 0, 0, false);

   SET_LO16(c->alu, LO16(c->alu) & (~INTM_FLAG));
   c->st0 &= INTM_FLAG;
   c->st0 |= LO16(c->alu);
   c->st0 |= 0x0400;
}

static void op_lst1(tms32025_t *c)
{
   read_operand(c, 0, 0, false);

   c->st1 = LO16(c->alu) | ST1_ONES;
   c->st0 &= (~ARP_REG);
   c->st0 |= (c->st1 & ARB_REG);
}

static void op_lt(tms32025_t *c)
{
   read_operand(c, 0, 0, true);
   c->t = LO16(c->alu);
}

static void op_lta(tms32025_t *c)
{
   c->old_acc = c->acc;
   read_operand(c, 0, 0, true);
   c->t = LO16(c->alu);
   shift_product(c);
   c->acc += c->alu;
   add_overflow(c, c->alu);
   add_carry(c);
}

static void op_ltd(tms32025_t *c)   {
   c->old_acc = c->acc;
   read_operand(c, 0, 0, true);
   c->t = LO16(c->alu);
   write_data(c, (UINT16)(c->address+1), LO16(c->alu));
   shift_product(c);
   c->acc += c->alu;
   add_overflow(c, c->alu);
   add_carry(c);
}

static void op_ltp(tms32025_t *c)
{
   c->old_acc = c->acc;
   read_operand(c, 0, 0, true);
   c->t = LO16(c->alu);
   shift_product(c);
   c->acc = c->alu;
}

static void op_lts(tms32025_t *c)
{
   c->old_acc = c->acc;
   read_operand(c, 0, 0, true);
   c->t = LO16(c->alu);
   shift_product(c);
   c->acc -= c->alu;
   sub_overflow(c, c->alu);
   sub_carry(c);
}

static void op_mac(tms32025_t *c)           {                               c->old_acc = c->acc;
   if (c->repeat) {
      c->pfc = read_program(c, c->pc);
      c->pc++;
   }
   shift_product(c);
   c->acc += c->alu;
   add_overflow(c, c->alu);
   add_carry(c);
   read_operand(c, 0, 0, true);
   c->t = LO16(c->alu);
   c->p = (UINT32)((INT32)((INT16)(LO16(c->alu))) * (INT16)(read_program(c, c->pfc)));
   c->pfc++;
   c->cycles += (2*CLK);
}

static void op_macd(tms32025_t *c)          {                                                   c->old_acc = c->acc;
   if (c->repeat) {
      c->pfc = read_program(c, c->pc);
      c->pc++;
   }
   shift_product(c);
   c->acc += c->alu;
   add_overflow(c, c->alu);
   add_carry(c);
   read_operand(c, 0, 0, true);
   if ((OP_L & 0x80) || c->repeat) {
      write_data(c, (UINT16)(c->address+1), LO16(c->alu));
   }
   c->t = LO16(c->alu);
   c->p = (UINT32)((INT32)((INT16)(LO16(c->alu))) * (INT16)(read_program(c, c->pfc)));
   c->pfc++;
   c->cycles += (2*CLK);
}

static void op_mar(tms32025_t *c)
{
   if (OP_L & 0x80) modify_ar(c, true);
}

static void op_mpy(tms32025_t *c)
{
   read_operand(c, 0, 0, true);
   c->p = (UINT32)((INT32)((INT16)(LO16(c->alu))) * (INT16)(c->t));
}

static void op_mpya(tms32025_t *c)
{
   c->old_acc = c->acc;
   shift_product(c);
   c->acc += c->alu;
   add_overflow(c, c->alu);
   add_carry(c);
   read_operand(c, 0, 0, true);
   c->p = (UINT32)((INT32)((INT16)(LO16(c->alu))) * (INT16)(c->t));
}

static void op_mpyk(tms32025_t *c)
{

   c->p = (UINT32)((INT32)((INT16)(c->t)) * ((INT32)((INT16)((UINT16)(c->opcode << 3))) >> 3));
}

static void op_mpys(tms32025_t *c)
{
   c->old_acc = c->acc;
   shift_product(c);
   c->acc -= c->alu;
   sub_overflow(c, c->alu);
   sub_carry(c);
   read_operand(c, 0, 0, true);
   c->p = (UINT32)((INT32)((INT16)(LO16(c->alu))) * (INT16)(c->t));
}

static void op_mpyu(tms32025_t *c)
{
   read_operand(c, 0, 0, true);
   c->p = (UINT32)(LO16(c->alu)) * (UINT32)(c->t);
}

static void op_neg(tms32025_t *c)
{
   if (c->acc == 0x80000000) {
      set0(c, OV_FLAG);
      if (OVM) c->acc = 0x7fffffff;
   }
   else c->acc = 0u - c->acc;
   if (c->acc) clear1(c, C_FLAG);
   else set1(c, C_FLAG);
}

static void op_norm(tms32025_t *c)
{
   if (c->acc != 0 && (INT32)(c->acc ^ (c->acc << 1)) >= 0)
   {
      clear1(c, TC_FLAG);
      c->acc <<= 1;
      modify_ar(c, true);
   }
   else set1(c, TC_FLAG);
}

static void op_or(tms32025_t *c)
{
   read_operand(c, 0, 0, true);
   SET_LO16(c->acc, LO16(c->acc) | LO16(c->alu));
}

static void op_ork(tms32025_t *c)
{
   c->alu = (UINT16)read_program(c, c->pc);
   c->pc++;
   c->alu <<= (OP_H & 0xf);
   c->acc |=  (c->alu);
}

static void op_out(tms32025_t *c)
{
   read_operand(c, 0, 0, true);
   c->changed = 1;
   c->bus->write_io(c->bus->object, OP_H & 0xf, LO16(c->alu));
}

static void op_pac(tms32025_t *c)
{
   shift_product(c);
   c->acc = c->alu;
}

static void op_pop(tms32025_t *c)
{
   c->acc = (UINT16)pop_stack(c);
}

static void op_popd(tms32025_t *c)
{
   c->alu = (UINT16)pop_stack(c);
   write_operand(c, LO16(c->alu));
}

static void op_pshd(tms32025_t *c)
{
   read_operand(c, 0, 0, true);
   push_stack(c, LO16(c->alu));
}

static void op_push(tms32025_t *c)
{
   push_stack(c, LO16(c->acc));
}

static void op_rc(tms32025_t *c)
{
   clear1(c, C_FLAG);
}

static void op_ret(tms32025_t *c)
{
   c->pc = pop_stack(c);
}

static void op_rfsm(tms32025_t *c)              {
   clear1(c, FSM_FLAG);
}

static void op_rhm(tms32025_t *c)
{
   clear1(c, HM_FLAG);
}

static void op_rol(tms32025_t *c)
{
   c->alu = c->acc;
   c->acc <<= 1;
   if (CARRY) c->acc |= 1;
   if (c->alu & 0x80000000) set1(c, C_FLAG);
   else clear1(c, C_FLAG);
}

static void op_ror(tms32025_t *c)
{
   c->alu = c->acc;
   c->acc >>= 1;
   if (CARRY) c->acc |= 0x80000000;
   if (c->alu & 1) set1(c, C_FLAG);
   else clear1(c, C_FLAG);
}

static void op_rovm(tms32025_t *c)
{
   clear0(c, OVM_FLAG);
}

static void op_rpt(tms32025_t *c)
{
   read_operand(c, 0, 0, true);
   c->rptc = (UINT8)(c->alu);
   c->repeat = 2;
}

static void op_rptk(tms32025_t *c)
{
   c->rptc = (UINT8)(OP_L);
   c->repeat = 2;
}

static void op_rsxm(tms32025_t *c)
{
   clear1(c, SXM_FLAG);
}

static void op_rtc(tms32025_t *c)
{
   clear1(c, TC_FLAG);
}

static void op_rtxm(tms32025_t *c)  {
   clear1(c, TXM_FLAG);
}

static void op_rxf(tms32025_t *c)
{
   clear1(c, XF_FLAG);
}

static void op_sach(tms32025_t *c)
{
   c->alu = (c->acc << (OP_H & 7));
   write_operand(c, HI16(c->alu));
}

static void op_sacl(tms32025_t *c)
{
   c->alu = (c->acc << (OP_H & 7));
   write_operand(c, LO16(c->alu));
}

static void op_sar(tms32025_t *c)
{
   write_operand(c, c->ar[OP_H & 7]);
}

static void op_sblk(tms32025_t *c)
{
   c->old_acc = c->acc;
   if (SXM) c->alu = SEXT16(read_program(c, c->pc));
   else     c->alu = (UINT16)read_program(c, c->pc);
   c->pc++;
   c->alu <<= (OP_H & 0xf);
   c->acc -= c->alu;
   sub_overflow(c, c->alu);
   sub_carry(c);
}

static void op_sbrk_ar(tms32025_t *c)
{
   c->ar[ARP] -= OP_L;
}

static void op_sc(tms32025_t *c)
{
   set1(c, C_FLAG);
}

static void op_sfl(tms32025_t *c)
{
   c->alu = c->acc;
   c->acc <<= 1;
   if (c->alu & 0x80000000) set1(c, C_FLAG);
   else clear1(c, C_FLAG);
}

static void op_sfr(tms32025_t *c)
{
   c->alu = c->acc;
   c->acc >>= 1;
   if (SXM) {
      if (c->alu & 0x80000000) c->acc |= 0x80000000;
   }
   if (c->alu & 1) set1(c, C_FLAG);
   else clear1(c, C_FLAG);
}

static void op_sfsm(tms32025_t *c)  {
   set1(c, FSM_FLAG);
}

static void op_shm(tms32025_t *c)
{
   set1(c, HM_FLAG);
}

static void op_sovm(tms32025_t *c)
{
   set0(c, OVM_FLAG);
}

static void op_spac(tms32025_t *c)
{
   c->old_acc = c->acc;
   shift_product(c);
   c->acc -= c->alu;
   sub_overflow(c, c->alu);
   sub_carry(c);
}

static void op_sph(tms32025_t *c)
{
   shift_product(c);
   write_operand(c, HI16(c->alu));
}

static void op_spl(tms32025_t *c)
{
   shift_product(c);
   write_operand(c, LO16(c->alu));
}

static void op_spm(tms32025_t *c)
{
   set_pm(c, (OP_L & 3) );
}

static void op_sqra(tms32025_t *c)
{
   c->old_acc = c->acc;
   shift_product(c);
   c->acc += c->alu;
   add_overflow(c, c->alu);
   add_carry(c);
   read_operand(c, 0, 0, true);
   c->t = LO16(c->alu);
   c->p = (UINT32)((INT32)((INT16)(LO16(c->alu))) * (INT16)(LO16(c->alu)));
}

static void op_sqrs(tms32025_t *c)
{
   c->old_acc = c->acc;
   shift_product(c);
   c->acc -= c->alu;
   sub_overflow(c, c->alu);
   sub_carry(c);
   read_operand(c, 0, 0, true);
   c->t = LO16(c->alu);
   c->p = (UINT32)((INT32)((INT16)(LO16(c->alu))) * (INT16)(LO16(c->alu)));
}

static void op_sst(tms32025_t *c)
{
   write_status(c, c->st0);
}

static void op_sst1(tms32025_t *c)
{
   write_status(c, c->st1);
}

static void op_ssxm(tms32025_t *c)
{
   set1(c, SXM_FLAG);
}

static void op_stc(tms32025_t *c)
{
   set1(c, TC_FLAG);
}

static void op_stxm(tms32025_t *c)      {
   set1(c, TXM_FLAG);
}

static void op_sub(tms32025_t *c)
{
   c->old_acc = c->acc;
   read_operand(c, (OP_H & 0xf), SXM, true);
   c->acc -= c->alu;
   sub_overflow(c, c->alu);
   sub_carry(c);
}

static void op_subb(tms32025_t *c)
{
   c->old_acc = c->acc;
   read_operand(c, 0, 0, true);
   if (CARRY == 0) c->acc--;
   c->acc -= c->alu;
   sub_overflow(c, c->alu);
   if (c->acc == c->old_acc) {}
   else sub_carry(c);
}

static void op_subc(tms32025_t *c)
{
   c->old_acc = c->acc;
   read_operand(c, 15, SXM, true);
   c->acc -= c->alu;
   if ((INT32)((c->old_acc ^ c->alu) & (c->old_acc ^ c->acc)) < 0) {
      set0(c, OV_FLAG);
   }
   sub_carry(c);
   if( c->old_acc >= c->alu ) {
      c->alu = c->acc;
      c->acc = c->acc << 1 | 1;
   }
   else {
      c->alu = c->acc;
      c->acc = c->old_acc << 1;
   }
}

static void op_subh(tms32025_t *c)
{
   c->old_acc = c->acc;
   read_operand(c, 0, 0, true);
   SET_HI16(c->acc, HI16(c->acc) - LO16(c->alu));
   if ((UINT16)(HI16(c->old_acc)) < (UINT16)(HI16(c->acc))) {
      clear1(c, C_FLAG);
   }
   if ((INT16)((HI16(c->old_acc) ^ LO16(c->alu)) & (HI16(c->old_acc) ^ HI16(c->acc))) < 0) {
      set0(c, OV_FLAG);
      if (OVM) SET_HI16(c->acc, ((INT16)(HI16(c->old_acc)) < 0) ? 0x8000 : 0x7fff);
   }
}

static void op_subk(tms32025_t *c)
{
   c->old_acc = c->acc;
   c->alu = OP_L;
   c->acc -= (c->alu & 0xff);
   sub_overflow(c, c->alu);
   sub_carry(c);
}

static void op_subs(tms32025_t *c)
{
   c->old_acc = c->acc;
   read_operand(c, 0, 0, true);
   c->acc -= LO16(c->alu);
   sub_overflow(c, c->alu);
   sub_carry(c);
}

static void op_subt(tms32025_t *c)
{
   c->old_acc = c->acc;
   read_operand(c, (c->t & 0xf), SXM, true);
   c->acc -= c->alu;
   sub_overflow(c, c->alu);
   sub_carry(c);
}

static void op_sxf(tms32025_t *c)
{
   set1(c, XF_FLAG);
}

static void op_tblr(tms32025_t *c)
{
   if (c->repeat) {
      c->pfc = LO16(c->acc);
   }
   SET_LO16(c->alu, read_program(c, c->pfc));
   if (CNF && ((UINT16)(c->pfc) >= 0xff00)) {}   else c->cycles += (1*CLK);
   write_operand(c, LO16(c->alu));
   c->pfc++;
}

static void op_tblw(tms32025_t *c)
{
   if (c->repeat) {
      c->pfc = LO16(c->acc);
   }
   c->cycles += (1*CLK);
   read_operand(c, 0, 0, true);
   if (c->external) c->cycles += (1*CLK);
   write_program(c, c->pfc, LO16(c->alu));
   c->pfc++;
}

static void op_trap(tms32025_t *c)
{
   push_stack(c, c->pc);
   c->pc = 0x001E;
}

static void op_xor(tms32025_t *c)
{
   read_operand(c, 0, 0, true);
   SET_LO16(c->acc, LO16(c->acc) ^ LO16(c->alu));
}

static void op_xork(tms32025_t *c)
{
   c->alu = read_program(c, c->pc);
   c->pc++;
   c->alu <<= (OP_H & 0xf);
   c->acc ^= c->alu;
}

static void op_zalh(tms32025_t *c)
{
   read_operand(c, 0, 0, true);
   c->acc = (UINT32)(LO16(c->alu)) << 16;
}

static void op_zalr(tms32025_t *c)
{
   read_operand(c, 0, 0, true);
   c->acc = ((UINT32)(LO16(c->alu)) << 16) | 0x8000;
}

static void op_zals(tms32025_t *c)
{
   read_operand(c, 0, 0, true);
   c->acc = LO16(c->alu);
}

/* Cycles and function, by the high byte */
static const struct opcode opcodes_main[256] =
{
   { 1, op_add }, { 1, op_add }, { 1, op_add }, { 1, op_add },
   { 1, op_add }, { 1, op_add }, { 1, op_add }, { 1, op_add },
   { 1, op_add }, { 1, op_add }, { 1, op_add }, { 1, op_add },
   { 1, op_add }, { 1, op_add }, { 1, op_add }, { 1, op_add },
   { 1, op_sub }, { 1, op_sub }, { 1, op_sub }, { 1, op_sub },
   { 1, op_sub }, { 1, op_sub }, { 1, op_sub }, { 1, op_sub },
   { 1, op_sub }, { 1, op_sub }, { 1, op_sub }, { 1, op_sub },
   { 1, op_sub }, { 1, op_sub }, { 1, op_sub }, { 1, op_sub },
   { 1, op_lac }, { 1, op_lac }, { 1, op_lac }, { 1, op_lac },
   { 1, op_lac }, { 1, op_lac }, { 1, op_lac }, { 1, op_lac },
   { 1, op_lac }, { 1, op_lac }, { 1, op_lac }, { 1, op_lac },
   { 1, op_lac }, { 1, op_lac }, { 1, op_lac }, { 1, op_lac },
   { 1, op_lar }, { 1, op_lar }, { 1, op_lar }, { 1, op_lar },
   { 1, op_lar }, { 1, op_lar }, { 1, op_lar }, { 1, op_lar },
   { 1, op_mpy }, { 1, op_sqra }, { 1, op_mpya }, { 1, op_mpys },
   { 1, op_lt }, { 1, op_lta }, { 1, op_ltp }, { 1, op_ltd },
   { 1, op_zalh }, { 1, op_zals }, { 1, op_lact }, { 1, op_addc },
   { 1, op_subh }, { 1, op_subs }, { 1, op_subt }, { 1, op_subc },
   { 1, op_addh }, { 1, op_adds }, { 1, op_addt }, { 1, op_rpt },
   { 1, op_xor }, { 1, op_or }, { 1, op_and }, { 1, op_subb },
   { 1, op_lst }, { 1, op_lst1 }, { 1, op_ldp }, { 1, op_lph },
   { 1, op_pshd }, { 1, op_mar }, { 1, op_dmov }, { 1, op_bitt },
   { 3, op_tblr }, { 2, op_tblw }, { 1, op_sqrs }, { 1, op_lts },
   { 2, op_macd }, { 2, op_mac }, { 2, op_bc }, { 2, op_bnc },
   { 1, op_sacl }, { 1, op_sacl }, { 1, op_sacl }, { 1, op_sacl },
   { 1, op_sacl }, { 1, op_sacl }, { 1, op_sacl }, { 1, op_sacl },
   { 1, op_sach }, { 1, op_sach }, { 1, op_sach }, { 1, op_sach },
   { 1, op_sach }, { 1, op_sach }, { 1, op_sach }, { 1, op_sach },
   { 1, op_sar }, { 1, op_sar }, { 1, op_sar }, { 1, op_sar },
   { 1, op_sar }, { 1, op_sar }, { 1, op_sar }, { 1, op_sar },
   { 1, op_sst }, { 1, op_sst1 }, { 1, op_popd }, { 1, op_zalr },
   { 1, op_spl }, { 1, op_sph }, { 1, op_adrk }, { 1, op_sbrk_ar },
   { 2, op_in }, { 2, op_in }, { 2, op_in }, { 2, op_in },
   { 2, op_in }, { 2, op_in }, { 2, op_in }, { 2, op_in },
   { 2, op_in }, { 2, op_in }, { 2, op_in }, { 2, op_in },
   { 2, op_in }, { 2, op_in }, { 2, op_in }, { 2, op_in },
   { 1, op_bit }, { 1, op_bit }, { 1, op_bit }, { 1, op_bit },
   { 1, op_bit }, { 1, op_bit }, { 1, op_bit }, { 1, op_bit },
   { 1, op_bit }, { 1, op_bit }, { 1, op_bit }, { 1, op_bit },
   { 1, op_bit }, { 1, op_bit }, { 1, op_bit }, { 1, op_bit },
   { 1, op_mpyk }, { 1, op_mpyk }, { 1, op_mpyk }, { 1, op_mpyk },
   { 1, op_mpyk }, { 1, op_mpyk }, { 1, op_mpyk }, { 1, op_mpyk },
   { 1, op_mpyk }, { 1, op_mpyk }, { 1, op_mpyk }, { 1, op_mpyk },
   { 1, op_mpyk }, { 1, op_mpyk }, { 1, op_mpyk }, { 1, op_mpyk },
   { 1, op_mpyk }, { 1, op_mpyk }, { 1, op_mpyk }, { 1, op_mpyk },
   { 1, op_mpyk }, { 1, op_mpyk }, { 1, op_mpyk }, { 1, op_mpyk },
   { 1, op_mpyk }, { 1, op_mpyk }, { 1, op_mpyk }, { 1, op_mpyk },
   { 1, op_mpyk }, { 1, op_mpyk }, { 1, op_mpyk }, { 1, op_mpyk },
   { 1, op_lark }, { 1, op_lark }, { 1, op_lark }, { 1, op_lark },
   { 1, op_lark }, { 1, op_lark }, { 1, op_lark }, { 1, op_lark },
   { 1, op_ldpk }, { 1, op_ldpk }, { 1, op_lack }, { 1, op_rptk },
   { 1, op_addk }, { 1, op_subk }, { 1, op_wrong }, { 1, op_mpyu },
   { 1, op_wrong }, { 1, op_wrong }, { 1, op_wrong }, { 1, op_wrong },
   { 1, op_wrong }, { 1, op_wrong }, { 1, op_wrong }, { 0, op_wrong },
   { 1, op_wrong }, { 1, op_wrong }, { 1, op_wrong }, { 1, op_wrong },
   { 1, op_wrong }, { 1, op_wrong }, { 1, op_wrong }, { 1, op_wrong },
   { 2, op_out }, { 2, op_out }, { 2, op_out }, { 2, op_out },
   { 2, op_out }, { 2, op_out }, { 2, op_out }, { 2, op_out },
   { 2, op_out }, { 2, op_out }, { 2, op_out }, { 2, op_out },
   { 2, op_out }, { 2, op_out }, { 2, op_out }, { 2, op_out },
   { 2, op_bv }, { 2, op_bgz }, { 2, op_blez }, { 2, op_blz },
   { 2, op_bgez }, { 2, op_bnz }, { 2, op_bz }, { 2, op_bnv },
   { 2, op_bbz }, { 2, op_bbnz }, { 2, op_bioz }, { 2, op_banz },
   { 2, op_blkp }, { 2, op_blkd }, { 2, op_call }, { 2, op_br },
};

/* Those of which the low byte says what they do: CExx */
static const struct opcode opcodes_ce[256] =
{
   { 1, op_eint }, { 1, op_dint }, { 1, op_rovm }, { 1, op_sovm },
   { 1, op_cnfd }, { 1, op_cnfp }, { 1, op_rsxm }, { 1, op_ssxm },
   { 1, op_spm }, { 1, op_spm }, { 1, op_spm }, { 1, op_spm },
   { 1, op_rxf }, { 1, op_sxf }, { 1, op_fort }, { 1, op_fort },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 1, op_pac }, { 1, op_apac }, { 1, op_spac }, { 0, op_illegal },
   { 1, op_sfl }, { 1, op_sfr }, { 0, op_illegal }, { 1, op_abst },
   { 1, op_push }, { 1, op_pop }, { 2, op_trap }, { 3, op_idle },
   { 1, op_rtxm }, { 1, op_stxm }, { 0, op_illegal }, { 1, op_neg },
   { 2, op_cala }, { 2, op_bacc }, { 2, op_ret }, { 1, op_cmpl },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 1, op_rc }, { 1, op_sc }, { 1, op_rtc }, { 1, op_stc },
   { 1, op_rol }, { 1, op_ror }, { 1, op_rfsm }, { 1, op_sfsm },
   { 1, op_rhm }, { 1, op_shm }, { 0, op_illegal }, { 0, op_illegal },
   { 1, op_conf }, { 1, op_conf }, { 1, op_conf }, { 1, op_conf },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 1, op_cmpr }, { 1, op_cmpr }, { 1, op_cmpr }, { 1, op_cmpr },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 1, op_norm }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 1, op_norm }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 1, op_norm }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 1, op_norm }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 1, op_norm }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 1, op_norm }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 1, op_norm }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 1, op_norm }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
   { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal }, { 0, op_illegal },
};

/* and Dxx0 to Dxx7 */
static const struct opcode opcodes_dx[8] =
{
   { 2, op_lrlk }, { 2, op_lalk }, { 2, op_adlk }, { 2, op_sblk },
   { 2, op_andk }, { 2, op_ork }, { 2, op_xork }, { 0, op_illegal },
};

/******************************************************************************
 Interrupts and Timer
******************************************************************************/

static int take_interrupt(tms32025_t *c)
{
   static const UINT8 vectors[] = { 0x02, 0x04, 0x06, 0x18, 0x1A, 0x1C };
   const unsigned waiting = c->ifr & c->imr & 0xFF;
   unsigned i;

   /* not right after EINT */
   if (INTM || c->opcode == 0xCE00 || !waiting)
      return 0;
   push_stack(c, c->pc);
   for (i = 0; i < sizeof(vectors); i++)
   {
      if (!(waiting & (1u << i)))
         continue;
      if (i == TMS32025_RINT)
         c->drr = c->bus->receive ? c->bus->receive(c->bus->object) : 0xFFFF;
      else if (i == TMS32025_XINT && c->bus->transmit)
         c->bus->transmit(c->bus->object, c->dxr);
      c->pc   = vectors[i];
      c->idle = 0;
      c->ifr &= (UINT8)~(1u << i);
      c->changed = 1;
      set0(c, INTM_FLAG);
      break;
   }
   return 3 * CLK;
}

static void run_timer(tms32025_t *c, int clocks)
{
   for (;;)
   {
      const int first = CLK - c->timer_clocks;
      int ticks;

      if (clocks < first)
      {
         c->timer_clocks = (UINT8)(c->timer_clocks + clocks);
         c->icount      -= clocks;
         return;
      }
      ticks = 1 + (clocks - first) / CLK;
      if (ticks <= c->tim)
      {
         c->icount      -= clocks;
         c->timer_clocks = (UINT8)(clocks - (ticks - 1) * CLK - first);
         c->tim          = (UINT16)(c->tim - ticks);
         return;
      }
      /* What the interrupt takes is all that is left */
      c->icount      -= first + CLK * c->tim;
      c->timer_clocks = 0;
      c->tim          = c->prd;
      c->ifr         |= 1 << TMS32025_TINT;
      c->changed      = 1;
      clocks          = take_interrupt(c);
   }
}

/******************************************************************************
 Running
******************************************************************************/

static INLINE void fetch(tms32025_t *c)
{
   c->ppc    = c->pc;
   c->opcode = (UINT16)read_program(c, c->pc);
   c->pc++;
}

static void execute(tms32025_t *c)
{
   const struct opcode *op;

   if (OP_H == 0xCE)
      op = &opcodes_ce[OP_L];
   else if ((c->opcode & 0xF0F8) == 0xD000)
      op = &opcodes_dx[c->opcode & 7];
   else
      op = &opcodes_main[OP_H];
   c->cycles += op->clocks * CLK;
   op->function(c);
}

/* SUBC is a step of a division, which is made of 16 of them. This does @count with the same operand. */
static void repeat_subc(tms32025_t *c, UINT32 value, unsigned count)
{
   UINT32 acc  = c->acc;
   UINT32 old  = c->old_acc;
   UINT32 rest = c->alu;
   bool over   = false;

   for (; count; count--)
   {
      old   = acc;
      rest  = old - value;
      over |= ((old ^ value) & (old ^ rest)) >> 31 != 0;
      acc   = old >= value ? rest << 1 | 1 : old << 1;
   }
   c->acc     = acc;
   c->old_acc = old;
   c->alu     = rest;
   c->st1     = (UINT16)((c->st1 & ~C_FLAG) | (old < rest ? 0 : C_FLAG) | ST1_ONES);
   if (over)
      set0(c, OV_FLAG);
}

/* Whether an operand is the same each time that it is read: memory, at an address that stays */
static bool is_fixed(const tms32025_t *c)
{
   UINT32 addr = c->opcode & 0x7F;

   if (c->opcode & 0x80)
   {
      if (c->opcode & 0x78)
         return false;
      addr = c->ar[ARP];
   }
   else
      addr |= DP;
   return addr < 0x400 ? addr >= 0x60 && addr < 0x80 : c->read_page[addr >> TMS32025_PAGE_SHIFT] != NULL;
}

/* RPT and RPTK have the next instruction executed several times */
static void repeat_next(tms32025_t *c)
{
   const struct opcode *op;

   fetch(c);
   c->cycles += CLK;
   c->repeat  = 1;
   op         = OP_H == 0xCE ? &opcodes_ce[OP_L] : &opcodes_main[OP_H];
   if (OP_H == 0x47 && c->rptc && is_fixed(c))
   {
      const unsigned count = c->rptc;

      read_operand(c, 15, SXM, true);
      repeat_subc(c, c->alu, count + 1);
      c->cycles += (int)(count + 1) * CLK;
      c->rptc    = 0xFF;
   }
   else do
   {
      c->cycles += CLK;
      op->function(c);
      if (c->repeat == 2)           /* what repeats can't be repeated: it would not end */
         op_wrong(c);
      c->repeat = 0;
      c->rptc--;
   } while (c->rptc != 0xFF && !c->dead);
   c->rptc   = 0;
   c->pfc    = c->pc;
   c->repeat = 1;
}

/* The last instruction went back to a place close to it. If nothing is different from the last time there, but for the
 * timer, it goes on like that: as many times as fit into the run and before the timer ends are left out. */
static void check_loop(tms32025_t *c)
{
   const bool same = !c->changed && c->loop_known && c->loop_pc == c->pc;

   if (same && c->loop_ifr == c->ifr && !memcmp(c->loop, c, sizeof(c->loop)))
   {
      const int length = c->loop_icount - c->icount;
      const int timer  = TIMER_LEFT(c);
      const int most   = MIN(c->icount, timer) - 1;

      if (length > 0 && most >= length)
         run_timer(c, most / length * length);
      c->loop_misses = 0;
   }
   else if (!c->changed)
   {
      if (!same)
         c->loop_misses = 0;
      else if (c->loop_misses < 10)
         c->loop_misses++;
      c->loop_skips = same ? (1u << c->loop_misses) - 1 : 0;
      memcpy(c->loop, c, sizeof(c->loop));
      c->loop_ifr = c->ifr;
   }
   c->loop_known  = !c->changed;
   c->loop_pc     = c->pc;
   c->loop_icount = c->icount;
   c->changed     = 0;
}

#define LONGEST_LOOP 8                  /* words */

/* Went back that far */
#define SHORT_LOOP(c) ((UINT16)((c)->ppc - (c)->pc) < LONGEST_LOOP)

#define CASES4(x)  case (x): case (x) + 1: case (x) + 2: case (x) + 3
#define CASES8(x)  CASES4(x): CASES4((x) + 4)
#define CASES16(x) CASES8(x): CASES8((x) + 8)

#define DO(op)     op(c); break
#define DO2(op)    op(c); cycles += CLK; break
#define BRANCH(op) op(c); cycles += CLK; goto branched

/* At least one instruction, until icount is down to limit, a short loop may have come to its end or there is something
 * special about the last one. What nearly all programs are made of is done here; for the rest there are the tables. */
static void run_until_limit(tms32025_t *c)
{
   const bool loops = c->bus->steady != NULL;
   UINT32 pc        = c->pc;
   const UINT16 *code = NULL;
   UINT32 code_page = ~(UINT32)0;       /* that it is */

   do
   {
      int cycles = CLK;
      UINT32 op;

      if ((c->ifr & c->imr) && !INTM)
      {
         cycles += take_interrupt(c);
         pc      = c->pc;
      }
      if (pc >> TMS32025_PAGE_SHIFT != code_page)
      {
         code_page = pc >> TMS32025_PAGE_SHIFT;
         /* The last one can have B0 */
         code      = code_page == TMS32025_PAGES - 1 && CNF ? NULL : c->program[code_page];
      }
      op        = code ? code[pc & TMS32025_PAGE_MASK] : (UINT16)read_program(c, pc);
      c->ppc    = (UINT16)pc;
      pc        = (pc + 1) & 0xFFFF;
      c->pc     = (UINT16)pc;
      c->opcode = (UINT16)op;
      switch (op >> 8)
      {
         CASES16(0x00): DO(op_add);
         CASES16(0x10): DO(op_sub);
         CASES16(0x20): DO(op_lac);
         CASES8(0x30):  DO(op_lar);
         case 0x38:     DO(op_mpy);
         case 0x39:     DO(op_sqra);
         case 0x3A:     DO(op_mpya);
         case 0x3B:     DO(op_mpys);
         case 0x3C:     DO(op_lt);
         case 0x3D:     DO(op_lta);
         case 0x3E:     DO(op_ltp);
         case 0x3F:     DO(op_ltd);
         case 0x40:     DO(op_zalh);
         case 0x41:     DO(op_zals);
         case 0x42:     DO(op_lact);
         case 0x44:     DO(op_subh);
         case 0x45:     DO(op_subs);
         case 0x48:     DO(op_addh);
         case 0x49:     DO(op_adds);
         case 0x4C:     DO(op_xor);
         case 0x4D:     DO(op_or);
         case 0x4E:     DO(op_and);
         case 0x52:     DO(op_ldp);
         case 0x55:     DO(op_mar);
         case 0x56:     DO(op_dmov);
         case 0x5B:     DO(op_lts);
         CASES8(0x60):  DO(op_sacl);
         CASES8(0x68):  DO(op_sach);
         CASES8(0x70):  DO(op_sar);
         case 0x7B:     DO(op_zalr);
         case 0x7C:     DO(op_spl);
         case 0x7D:     DO(op_sph);
         case 0x7E:     DO(op_adrk);
         case 0x7F:     DO(op_sbrk_ar);
         CASES16(0x80): DO2(op_in);
         CASES16(0x90): DO(op_bit);
         CASES16(0xA0): CASES16(0xB0): DO(op_mpyk);
         CASES8(0xC0):  DO(op_lark);
         case 0xC8: case 0xC9: DO(op_ldpk);
         case 0xCA:     DO(op_lack);
         case 0xCC:     DO(op_addk);
         case 0xCD:     DO(op_subk);
         case 0xCF:     DO(op_mpyu);
         CASES16(0xE0): DO2(op_out);
         case 0x5E:     BRANCH(op_bc);
         case 0x5F:     BRANCH(op_bnc);
         case 0xF1:     BRANCH(op_bgz);
         case 0xF2:     BRANCH(op_blez);
         case 0xF3:     BRANCH(op_blz);
         case 0xF4:     BRANCH(op_bgez);
         case 0xF5:     BRANCH(op_bnz);
         case 0xF6:     BRANCH(op_bz);
         case 0xF8:     BRANCH(op_bbz);
         case 0xF9:     BRANCH(op_bbnz);
         case 0xFB:     BRANCH(op_banz);
         case 0xFE:     BRANCH(op_call);
         case 0xFF:     BRANCH(op_br);
         CASES16(0xD0):
            switch (op & 0xFF)
            {
               case 0: DO2(op_lrlk);
               case 1: DO2(op_lalk);
               case 2: DO2(op_adlk);
               case 3: DO2(op_sblk);
               case 4: DO2(op_andk);
               case 5: DO2(op_ork);
               default: goto other;
            }
            pc = c->pc;
            break;
         case 0xCE:
            switch (op & 0xFF)
            {
               case 0x06: DO(op_rsxm);
               case 0x07: DO(op_ssxm);
               case 0x14: DO(op_pac);
               case 0x15: DO(op_apac);
               case 0x16: DO(op_spac);
               case 0x18: DO(op_sfl);
               case 0x19: DO(op_sfr);
               case 0x1B: DO(op_abst);
               case 0x23: DO(op_neg);
               case 0x27: DO(op_cmpl);
               default: goto other;
            }
            break;
         default:
other:
            c->cycles = cycles - CLK;
            execute(c);
            if (c->repeat == 2)
               repeat_next(c);
            if (c->dead)
               return;
            cycles    = c->cycles;
            code_page = ~(UINT32)0;
            goto branched;
      }
      c->icount -= cycles;
      continue;

branched:
      pc         = c->pc;
      c->icount -= cycles;
      if (loops && SHORT_LOOP(c))
         return;
   } while (c->icount > c->limit);
}

/******************************************************************************
 For the Recompiler
******************************************************************************/

#ifdef TMS32025_JIT
void tms32025_interpret(tms32025_t *c)
{
   run_until_limit(c);
}

void tms32025_step(tms32025_t *c)
{
   int cycles = 0;

   if ((c->ifr & c->imr) && !INTM)
      cycles  = take_interrupt(c);
   fetch(c);
   c->cycles  = cycles;
   execute(c);
   if (c->repeat == 2)
      repeat_next(c);
   if (!c->dead)
      c->icount -= c->cycles;
}

void tms32025_operate(tms32025_t *c, UINT32 op)
{
   c->opcode = (UINT16)op;
   if (OP_H == 0xCE)
      opcodes_ce[OP_L].function(c);
   else
      opcodes_main[OP_H].function(c);
}

UINT32 tms32025_read(tms32025_t *c, UINT32 addr)
{
   return read_data(c, addr);
}

void tms32025_write(tms32025_t *c, UINT32 addr, UINT32 value)
{
   write_data(c, addr, LO16(value));
}

void tms32025_push(tms32025_t *c, UINT32 value)
{
   push_stack(c, value);
}

UINT32 tms32025_pop(tms32025_t *c)
{
   return pop_stack(c);
}

void tms32025_divide(tms32025_t *c, UINT32 value, unsigned count)
{
   repeat_subc(c, value, count);
}
#endif

static bool jit_enabled = true;

void tms32025_set_jit_enabled(bool on)
{
   jit_enabled = on;
}

bool tms32025_get_jit_enabled(void)
{
   return jit_enabled;
}

void tms32025_use_jit(tms32025_t *c, bool on)
{
#ifdef TMS32025_JIT
   if (on && !c->jit && !c->jit_failed)
      c->jit_failed = !tms32025_jit_create(c);
   else if (!on && c->jit)
      tms32025_jit_free(c);
#else
   (void)c;
   (void)on;
#endif
}

void tms32025_free(tms32025_t *c)
{
   tms32025_use_jit(c, false);
}

void tms32025_program_written(tms32025_t *c, UINT32 addr)
{
#ifdef TMS32025_JIT
   if (c->jit)
      tms32025_jit_written(c, addr);
#else
   (void)c;
   (void)addr;
#endif
}

int tms32025_run(tms32025_t *c, int clocks)
{
   if (c->dead)
      return clocks;
   c->icount = clocks;
   c->left   = 0;
   /* It may be another world since the last time */
   c->changed    = 1;
   c->loop_known = 0;

   if (c->idle && c->ifr && c->icount > 0)
      c->icount -= take_interrupt(c);
   while (c->idle && c->icount > 0)
      run_timer(c, c->icount);

   c->timed = c->icount;
   while (c->icount > 0)
   {
      int end;

      set_limit(c);
#ifdef TMS32025_JIT
      if (c->jit)
         tms32025_jit_run(c);
      else
#endif
         run_until_limit(c);
      if (c->dead)
         return clocks;
      end = c->timed - TIMER_LEFT(c);
      if (c->icount > end)
         sync_timer(c);
      else
      {
         /* It ended within the last instruction. The rest of that is lost. */
         c->icount = c->timed;
         run_timer(c, c->timed - end);
      }
      while (c->idle && c->icount > 0)
         run_timer(c, c->icount);
      if (SHORT_LOOP(c) && c->bus->steady && c->icount > 0)
         check_loop(c);
      c->timed = c->icount;
   }
   return clocks - c->left - c->icount;
}

void tms32025_stop(tms32025_t *c)
{
   c->left  += c->icount;
   c->timed -= c->icount;
   c->icount = 0;
   c->limit  = 0;
}

void tms32025_interrupt(tms32025_t *c, enum tms32025_irq irq)
{
   c->ifr |= (UINT8)(1u << irq);
}

/******************************************************************************
 Setup
******************************************************************************/

void tms32025_init(tms32025_t *c, const tms32025_bus_t *bus, const UINT16 *rom)
{
   unsigned i;

   memset(c, 0, sizeof(*c));
   c->bus = bus;
   memcpy(c->program, bus->program, sizeof(c->program));
   for (i = 0; i < TMS32025_PAGES; i++)
      c->read_page[i] = bus->data[i] ? bus->data[i] : bus->data_read[i];
   if (rom)
      c->program[0] = rom;
   c->st1    = ST1_ONES;
   c->repeat = 1;
}

void tms32025_reset(tms32025_t *c)
{
   c->pc     = 0;
   c->st0    = (UINT16)((c->st0 | INTM_FLAG | ST0_ONES) & ~OV_FLAG);
   c->st1    = (UINT16)((c->st1 | SXM_FLAG | C_FLAG | HM_FLAG | FSM_FLAG | XF_FLAG | ST1_ONES)
         & ~(CNF_FLAG | FO_FLAG | TXM_FLAG | PM_REG));
   c->rptc   = 0;
   c->ifr    = 0;
   c->greg   = 0;
   c->tim    = 0xFFFF;
   c->prd    = 0xFFFF;
   c->imr    = 0xFFC0;
   c->idle   = 0;
   c->repeat = 1;
   c->dead   = 0;
}

/******************************************************************************
 States
******************************************************************************/

void tms32025_save_state(const tms32025_t *c, blockfile_t *file, const char *name)
{
   blockfile_new_block(file, name, "");
   blockfile_write(file, c, offsetof(tms32025_t, bus));
}

void tms32025_load_state(tms32025_t *c, blockfile_t *file, const char *name)
{
   if (blockfile_find_block(file, name))
      blockfile_read(file, c, offsetof(tms32025_t, bus));
#ifdef TMS32025_JIT
   if (c->jit)                          /* the programs are others, too */
      tms32025_jit_flush(c);
#endif
}
