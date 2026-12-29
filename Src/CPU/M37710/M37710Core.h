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
 * M37710Core.h
 *
 * Registers, addresses and stack for the instructions in M37710Ops.h. Part of
 * M37710.c.
 *
 * Based on original work by R. Belmont and Karl Stenerud in MAME. Portions Copyright
 * (c) R. Belmont and Karl Stenerud, used under the BSD 3-Clause License.
 */

#ifndef INCLUDED_M37710CORE_H
#define INCLUDED_M37710CORE_H

/* ======================================================================== */
/* ================================ GENERAL =============================== */
/* ======================================================================== */

#define MAKE_INT_8(A)   (INT8)((A)&0xff)
#define MAKE_UINT_8(A)  ((A)&0xff)
#define MAKE_UINT_16(A) ((A)&0xffff)
#define MAKE_UINT_24(A) ((A)&0xffffff)

/* Bits */
#define BIT_0       0x01
#define BIT_1       0x02
#define BIT_2       0x04
#define BIT_3       0x08
#define BIT_4       0x10
#define BIT_5       0x20
#define BIT_6       0x40
#define BIT_7       0x80

/* ======================================================================== */
/* ================================== CPU ================================= */
/* ======================================================================== */

#define REG_A           c->a         /* Accumulator */
#define REG_B           c->b         /* Accumulator hi byte */
#define REG_BA          c->ba        /* Secondary Accumulator */
#define REG_BB          c->bb        /* Secondary Accumulator hi byte */
#define REG_X           c->x         /* Index X Register */
#define REG_Y           c->y         /* Index Y Register */
#define REG_XH          c->xh        /* X high byte */
#define REG_YH          c->yh        /* Y high byte */
#define REG_S           c->s         /* Stack Pointer */
#define REG_PC          c->pc        /* Program Counter */
#define REG_PPC         c->ppc       /* Previous Program Counter */
#define REG_PG          c->pg        /* Program Bank */
#define REG_DT          c->dt        /* Data Bank */
#define REG_DPR         c->dpr       /* Direct Page Register */
#define FLAG_M          c->flag_m    /* Memory/Accumulator Select Flag */
#define FLAG_X          c->flag_x    /* Index Select Flag */
#define FLAG_N          c->flag_n    /* Negative Flag */
#define FLAG_V          c->flag_v    /* Overflow Flag */
#define FLAG_D          c->flag_d    /* Decimal Mode Flag */
#define FLAG_I          c->flag_i    /* Interrupt Mask Flag */
#define FLAG_Z          c->flag_z    /* Zero Flag (inverted) */
#define FLAG_C          c->flag_c    /* Carry Flag */
#define LINE_IRQ        c->line_irq  /* Status of the IRQ line */
#define REG_IR          c->ir        /* Instruction Register */
#define REG_IM          c->im        /* Immediate load value */
#define REG_IM2         c->im2       /* Immediate load target */
#define CLOCKS          c->icount    /* Clock cycles remaining */
#define CPU_STOPPED     c->stopped   /* Stopped status of the CPU */

#define SRC         c->source        /* Source Operand */
#define DST         c->destination   /* Destination Operand */

#define STOP_LEVEL_WAI  1
#define STOP_LEVEL_STOP 2

/* ======================================================================== */
/* ================================= CLOCK ================================ */
/* ======================================================================== */

#define CLK_OP          1
#define CLK_R8          1
#define CLK_R16         2
#define CLK_R24         3
#define CLK_W8          1
#define CLK_W16         2
#define CLK_W24         3
#define CLK_RMW8        3
#define CLK_RMW16       5

#define CLK_IMPLIED     1
#define CLK_IMPLIED     1
#define CLK_RELATIVE_8  1
#define CLK_RELATIVE_16 2
#define CLK_IMM         0
#define CLK_AI          4
#define CLK_AXI         4
#define CLK_A           2
#define CLK_AL          3
#define CLK_ALX         3
#define CLK_AX          2
#define CLK_AY          2
#define CLK_D           1
#define CLK_DI          3
#define CLK_DIY         3
#define CLK_DLI         4
#define CLK_DLIY        4
#define CLK_DX          2
#define CLK_DXI         4
#define CLK_DY          2
#define CLK_S           2
#define CLK_SIY         5

/* AX and AY addressing modes take 1 extra cycle when writing */
#define CLK_W_IMM       0
#define CLK_W_AI        4
#define CLK_W_AXI       4
#define CLK_W_A         2
#define CLK_W_AL        3
#define CLK_W_ALX       3
#define CLK_W_AX        3
#define CLK_W_AY        3
#define CLK_W_D         1
#define CLK_W_DI        3
#define CLK_W_DIY       3
#define CLK_W_DLI       4
#define CLK_W_DLIY      4
#define CLK_W_DX        2
#define CLK_W_DXI       4
#define CLK_W_DY        2
#define CLK_W_S         2
#define CLK_W_SIY       5

#define CLK(A)          CLOCKS -= (A)
/* Until the next timer is due */
#define USE_ALL_CLKS()  do { if (CLOCKS > c->icount_stop) CLOCKS = c->icount_stop; } while (0)

/* ======================================================================== */
/* ============================ STATUS REGISTER =========================== */
/* ======================================================================== */

/* Flag positions in Processor Status Register */
/* common */
#define FLAGPOS_N       BIT_7   /* Negative         */
#define FLAGPOS_V       BIT_6   /* Overflow         */
#define FLAGPOS_D       BIT_3   /* Decimal Mode     */
#define FLAGPOS_I       BIT_2   /* Interrupt Mask   */
#define FLAGPOS_Z       BIT_1   /* Zero             */
#define FLAGPOS_C       BIT_0   /* Carry            */
/* emulation */
#define FLAGPOS_R       BIT_5   /* Reserved         */
#define FLAGPOS_B       BIT_4   /* BRK Instruction  */
/* native */
#define FLAGPOS_M       BIT_5   /* Mem/Reg Select   */
#define FLAGPOS_X       BIT_4   /* Index Select     */

#define EFLAG_SET       1
#define EFLAG_CLEAR     0
#define MFLAG_SET       FLAGPOS_M
#define MFLAG_CLEAR     0
#define XFLAG_SET       FLAGPOS_X
#define XFLAG_CLEAR     0
#define NFLAG_SET       0x80
#define NFLAG_CLEAR     0
#define VFLAG_SET       0x80
#define VFLAG_CLEAR     0
#define DFLAG_SET       FLAGPOS_D
#define DFLAG_CLEAR     0
#define IFLAG_SET       FLAGPOS_I
#define IFLAG_CLEAR     0
#define BFLAG_SET       FLAGPOS_B
#define BFLAG_CLEAR     0
#define ZFLAG_SET       0
#define ZFLAG_CLEAR     1
#define CFLAG_SET       0x100
#define CFLAG_CLEAR     0

/* Condition code tests */
#define COND_CC()       (!(FLAG_C&0x100))   /* Carry Clear */
#define COND_CS()       (FLAG_C&0x100)      /* Carry Set */
#define COND_EQ()       (!FLAG_Z)           /* Equal */
#define COND_NE()       FLAG_Z              /* Not Equal */
#define COND_MI()       (FLAG_N&0x80)       /* Minus */
#define COND_PL()       (!(FLAG_N&0x80))    /* Plus */
#define COND_VC()       (!(FLAG_V&0x80))    /* Overflow Clear */
#define COND_VS()       (FLAG_V&0x80)       /* Overflow Set */

/* Set Overflow flag in math operations */
#define VFLAG_ADD_8(S, D, R)    ((S^R) & (D^R))
#define VFLAG_ADD_16(S, D, R)   (((S^R) & (D^R))>>8)
#define VFLAG_SUB_8(S, D, R)    ((S^D) & (R^D))
#define VFLAG_SUB_16(S, D, R)   (((S^D) & (R^D))>>8)

#define CFLAG_8(A)      (A)
#define CFLAG_16(A)     ((A)>>8)
#define NFLAG_8(A)      (A)
#define NFLAG_16(A)     ((A)>>8)

#define CFLAG_1()       ((FLAG_C>>8)&1)

/* ======================================================================== */
/* ========================== EFFECTIVE ADDRESSES ========================= */
/* ======================================================================== */

/* Effective-address based memory access macros */
#define read_8_NORM(A)      read_8_normal(c, A)
#define read_8_IMM(A)       read_8_immediate(c, A)
#define read_8_D(A)         read_8_direct(c, A)
#define read_8_A(A)         read_8_normal(c, A)
#define read_8_AL(A)        read_8_normal(c, A)
#define read_8_DX(A)        read_8_direct(c, A)
#define read_8_DY(A)        read_8_direct(c, A)
#define read_8_AX(A)        read_8_normal(c, A)
#define read_8_ALX(A)       read_8_normal(c, A)
#define read_8_AY(A)        read_8_normal(c, A)
#define read_8_DI(A)        read_8_normal(c, A)
#define read_8_DLI(A)       read_8_normal(c, A)
#define read_8_AI(A)        read_8_normal(c, A)
#define read_8_ALI(A)       read_8_normal(c, A)
#define read_8_DXI(A)       read_8_normal(c, A)
#define read_8_DIY(A)       read_8_normal(c, A)
#define read_8_DLIY(A)      read_8_normal(c, A)
#define read_8_AXI(A)       read_8_normal(c, A)
#define read_8_S(A)         read_8_normal(c, A)
#define read_8_SIY(A)       read_8_normal(c, A)

#define read_16_NORM(A)     read_16_normal(c, A)
#define read_16_IMM(A)      read_16_immediate(c, A)
#define read_16_D(A)        read_16_direct(c, A)
#define read_16_A(A)        read_16_normal(c, A)
#define read_16_AL(A)       read_16_normal(c, A)
#define read_16_DX(A)       read_16_direct(c, A)
#define read_16_DY(A)       read_16_direct(c, A)
#define read_16_AX(A)       read_16_normal(c, A)
#define read_16_ALX(A)      read_16_normal(c, A)
#define read_16_AY(A)       read_16_normal(c, A)
#define read_16_DI(A)       read_16_normal(c, A)
#define read_16_DLI(A)      read_16_normal(c, A)
#define read_16_AI(A)       read_16_normal(c, A)
#define read_16_ALI(A)      read_16_normal(c, A)
#define read_16_DXI(A)      read_16_normal(c, A)
#define read_16_DIY(A)      read_16_normal(c, A)
#define read_16_DLIY(A)     read_16_normal(c, A)
#define read_16_AXI(A)      read_16_normal(c, A)
#define read_16_S(A)        read_16_normal(c, A)
#define read_16_SIY(A)      read_16_normal(c, A)

#define read_24_NORM(A)     read_24_normal(c, A)
#define read_24_IMM(A)      read_24_immediate(c, A)
#define read_24_D(A)        read_24_direct(c, A)
#define read_24_A(A)        read_24_normal(c, A)
#define read_24_AL(A)       read_24_normal(c, A)
#define read_24_DX(A)       read_24_direct(c, A)
#define read_24_DY(A)       read_24_direct(c, A)
#define read_24_AX(A)       read_24_normal(c, A)
#define read_24_ALX(A)      read_24_normal(c, A)
#define read_24_AY(A)       read_24_normal(c, A)
#define read_24_DI(A)       read_24_normal(c, A)
#define read_24_DLI(A)      read_24_normal(c, A)
#define read_24_AI(A)       read_24_normal(c, A)
#define read_24_ALI(A)      read_24_normal(c, A)
#define read_24_DXI(A)      read_24_normal(c, A)
#define read_24_DIY(A)      read_24_normal(c, A)
#define read_24_DLIY(A)     read_24_normal(c, A)
#define read_24_AXI(A)      read_24_normal(c, A)
#define read_24_S(A)        read_24_normal(c, A)
#define read_24_SIY(A)      read_24_normal(c, A)

#define write_8_NORM(A, V)  write_8_normal(c, A, V)
#define write_8_D(A, V)     write_8_direct(c, A, V)
#define write_8_A(A, V)     write_8_normal(c, A, V)
#define write_8_AL(A, V)    write_8_normal(c, A, V)
#define write_8_DX(A, V)    write_8_direct(c, A, V)
#define write_8_DY(A, V)    write_8_direct(c, A, V)
#define write_8_AX(A, V)    write_8_normal(c, A, V)
#define write_8_ALX(A, V)   write_8_normal(c, A, V)
#define write_8_AY(A, V)    write_8_normal(c, A, V)
#define write_8_DI(A, V)    write_8_normal(c, A, V)
#define write_8_DLI(A, V)   write_8_normal(c, A, V)
#define write_8_AI(A, V)    write_8_normal(c, A, V)
#define write_8_ALI(A, V)   write_8_normal(c, A, V)
#define write_8_DXI(A, V)   write_8_normal(c, A, V)
#define write_8_DIY(A, V)   write_8_normal(c, A, V)
#define write_8_DLIY(A, V)  write_8_normal(c, A, V)
#define write_8_AXI(A, V)   write_8_normal(c, A, V)
#define write_8_S(A, V)     write_8_normal(c, A, V)
#define write_8_SIY(A, V)   write_8_normal(c, A, V)

#define write_16_NORM(A, V) write_16_normal(c, A, V)
#define write_16_D(A, V)    write_16_direct(c, A, V)
#define write_16_A(A, V)    write_16_normal(c, A, V)
#define write_16_AL(A, V)   write_16_normal(c, A, V)
#define write_16_DX(A, V)   write_16_direct(c, A, V)
#define write_16_DY(A, V)   write_16_direct(c, A, V)
#define write_16_AX(A, V)   write_16_normal(c, A, V)
#define write_16_ALX(A, V)  write_16_normal(c, A, V)
#define write_16_AY(A, V)   write_16_normal(c, A, V)
#define write_16_DI(A, V)   write_16_normal(c, A, V)
#define write_16_DLI(A, V)  write_16_normal(c, A, V)
#define write_16_AI(A, V)   write_16_normal(c, A, V)
#define write_16_ALI(A, V)  write_16_normal(c, A, V)
#define write_16_DXI(A, V)  write_16_normal(c, A, V)
#define write_16_DIY(A, V)  write_16_normal(c, A, V)
#define write_16_DLIY(A, V) write_16_normal(c, A, V)
#define write_16_AXI(A, V)  write_16_normal(c, A, V)
#define write_16_S(A, V)    write_16_normal(c, A, V)
#define write_16_SIY(A, V)  write_16_normal(c, A, V)

#define OPER_8_IMM()        read_8_IMM(EA_IMM8(c))
#define OPER_8_D()          read_8_D(EA_D(c))
#define OPER_8_A()          read_8_A(EA_A(c))
#define OPER_8_AL()         read_8_AL(EA_AL(c))
#define OPER_8_DX()         read_8_DX(EA_DX(c))
#define OPER_8_DY()         read_8_DY(EA_DY(c))
#define OPER_8_AX()         read_8_AX(EA_AX(c))
#define OPER_8_ALX()        read_8_ALX(EA_ALX(c))
#define OPER_8_AY()         read_8_AY(EA_AY(c))
#define OPER_8_DI()         read_8_DI(EA_DI(c))
#define OPER_8_DLI()        read_8_DLI(EA_DLI(c))
#define OPER_8_AI()         read_8_AI(EA_AI(c))
#define OPER_8_ALI()        read_8_ALI(EA_ALI(c))
#define OPER_8_DXI()        read_8_DXI(EA_DXI(c))
#define OPER_8_DIY()        read_8_DIY(EA_DIY(c))
#define OPER_8_DLIY()       read_8_DLIY(EA_DLIY(c))
#define OPER_8_AXI()        read_8_AXI(EA_AXI(c))
#define OPER_8_S()          read_8_S(EA_S(c))
#define OPER_8_SIY()        read_8_SIY(EA_SIY(c))

#define OPER_16_IMM()       read_16_IMM(EA_IMM16(c))
#define OPER_16_D()         read_16_D(EA_D(c))
#define OPER_16_A()         read_16_A(EA_A(c))
#define OPER_16_AL()        read_16_AL(EA_AL(c))
#define OPER_16_DX()        read_16_DX(EA_DX(c))
#define OPER_16_DY()        read_16_DY(EA_DY(c))
#define OPER_16_AX()        read_16_AX(EA_AX(c))
#define OPER_16_ALX()       read_16_ALX(EA_ALX(c))
#define OPER_16_AY()        read_16_AY(EA_AY(c))
#define OPER_16_DI()        read_16_DI(EA_DI(c))
#define OPER_16_DLI()       read_16_DLI(EA_DLI(c))
#define OPER_16_AI()        read_16_AI(EA_AI(c))
#define OPER_16_ALI()       read_16_ALI(EA_ALI(c))
#define OPER_16_DXI()       read_16_DXI(EA_DXI(c))
#define OPER_16_DIY()       read_16_DIY(EA_DIY(c))
#define OPER_16_DLIY()      read_16_DLIY(EA_DLIY(c))
#define OPER_16_AXI()       read_16_AXI(EA_AXI(c))
#define OPER_16_S()         read_16_S(EA_S(c))
#define OPER_16_SIY()       read_16_SIY(EA_SIY(c))

#define OPER_24_IMM()       read_24_IMM(EA_IMM24(c))
#define OPER_24_D()         read_24_D(EA_D(c))
#define OPER_24_A()         read_24_A(EA_A(c))
#define OPER_24_AL()        read_24_AL(EA_AL(c))
#define OPER_24_DX()        read_24_DX(EA_DX(c))
#define OPER_24_DY()        read_24_DY(EA_DY(c))
#define OPER_24_AX()        read_24_AX(EA_AX(c))
#define OPER_24_ALX()       read_24_ALX(EA_ALX(c))
#define OPER_24_AY()        read_24_AY(EA_AY(c))
#define OPER_24_DI()        read_24_DI(EA_DI(c))
#define OPER_24_DLI()       read_24_DLI(EA_DLI(c))
#define OPER_24_AI()        read_24_AI(EA_AI(c))
#define OPER_24_ALI()       read_24_ALI(EA_ALI(c))
#define OPER_24_DXI()       read_24_DXI(EA_DXI(c))
#define OPER_24_DIY()       read_24_DIY(EA_DIY(c))
#define OPER_24_DLIY()      read_24_DLIY(EA_DLIY(c))
#define OPER_24_AXI()       read_24_AXI(EA_AXI(c))
#define OPER_24_S()         read_24_S(EA_S(c))
#define OPER_24_SIY()       read_24_SIY(EA_SIY(c))

/* Several bytes are read in the order that their addresses are in */

static INLINE UINT32 read_16_immediate(m37710_t *c, UINT32 address)
{
   UINT32 value;
   if (!(address & 1))
      return read_word(c, address);
   value = read_byte(c, address);
   return value | (UINT32)read_byte(c, address + 1) << 8;
}

static INLINE UINT32 read_24_normal(m37710_t *c, UINT32 address)
{
   UINT32 value;
   if (address & 1)
   {
      value = read_byte(c, address);
      return value | (UINT32)read_unaligned(c, address + 1) << 8;
   }
   value = read_unaligned(c, address);
   return value | (UINT32)read_byte(c, address + 2) << 16;
}

#define read_24_immediate          read_24_normal
#define read_24_direct             read_24_normal
#define read_8_normal              read_byte
#define read_8_immediate           read_byte
#define read_8_direct              read_byte
#define read_16_normal             read_unaligned
#define read_16_direct             read_unaligned
#define write_8_normal(c, a, v)    write_byte(c, a, (UINT8)(v))
#define write_8_direct(c, a, v)    write_byte(c, a, (UINT8)(v))
#define write_16_normal(c, a, v)   write_unaligned(c, a, (UINT16)(v))
#define write_16_direct(c, a, v)   write_unaligned(c, a, (UINT16)(v))

/* ======================================================================== */
/* ================================= STACK ================================ */
/* ======================================================================== */

static INLINE void push_8(m37710_t *c, UINT32 value)
{
   write_byte(c, REG_S, (UINT8)(value));
   REG_S = MAKE_UINT_16(REG_S-1);
}

static INLINE UINT32 pull_8(m37710_t *c)
{
   REG_S = MAKE_UINT_16(REG_S+1);
   return read_byte(c, REG_S);
}

static INLINE void push_16(m37710_t *c, UINT32 value)
{
   push_8(c, value>>8);
   push_8(c, value);
}

static INLINE UINT32 pull_16(m37710_t *c)
{
   UINT32 res = pull_8(c);
   return res | (pull_8(c) << 8);
}

static INLINE void push_24(m37710_t *c, UINT32 value)
{
   push_8(c, value>>16);
   push_8(c, (value>>8));
   push_8(c, value);
}

static INLINE UINT32 pull_24(m37710_t *c)
{
   UINT32 res = pull_8(c);
   res |= pull_8(c) << 8;
   return res | (pull_8(c) << 16);
}

/* ======================================================================== */
/* ============================ PROGRAM COUNTER =========================== */
/* ======================================================================== */

static INLINE void jump_16(m37710_t *c, UINT32 address)
{
   REG_PC = MAKE_UINT_16(address);
}

static INLINE void jump_24(m37710_t *c, UINT32 address)
{
   REG_PG = address&0xff0000;
   REG_PC = MAKE_UINT_16(address);
}

static INLINE void branch_8(m37710_t *c, UINT32 offset)
{
   REG_PC = MAKE_UINT_16(REG_PC + MAKE_INT_8(offset));
}

static INLINE void branch_16(m37710_t *c, UINT32 offset)
{
   REG_PC = MAKE_UINT_16(REG_PC + offset);
}

/* ======================================================================== */
/* ============================ STATUS REGISTER =========================== */
/* ======================================================================== */

static INLINE UINT32 get_reg_ps(m37710_t *c)
{
   return  (FLAG_N&0x80)       |
         ((FLAG_V>>1)&0x40)  |
         FLAG_M              |
         FLAG_X              |
         FLAG_D              |
         FLAG_I              |
         ((!FLAG_Z)<<1)      |
         ((FLAG_C>>8)&1);
}

static INLINE void set_reg_ipl(m37710_t *c, UINT32 value)
{
   c->ipl = value & 7;
}

/* ======================================================================== */
/* ============================= ADDRESS MODES ============================ */
/* ======================================================================== */

static INLINE UINT32 EA_IMM8(m37710_t *c)  {REG_PC += 1; return REG_PG | MAKE_UINT_16(REG_PC-1);}
static INLINE UINT32 EA_IMM16(m37710_t *c) {REG_PC += 2; return REG_PG | MAKE_UINT_16(REG_PC-2);}
static INLINE UINT32 EA_IMM24(m37710_t *c) {REG_PC += 3; return REG_PG | MAKE_UINT_16(REG_PC-3);}
static INLINE UINT32 EA_D(m37710_t *c)     {if(MAKE_UINT_8(REG_DPR)) CLK(1); return MAKE_UINT_16(REG_DPR + OPER_8_IMM());}
static INLINE UINT32 EA_A(m37710_t *c)     {return REG_DT | OPER_16_IMM();}
static INLINE UINT32 EA_AL(m37710_t *c)    {return OPER_24_IMM();}
static INLINE UINT32 EA_DX(m37710_t *c)    {return MAKE_UINT_16(REG_DPR + OPER_8_IMM() + REG_X);}
static INLINE UINT32 EA_DY(m37710_t *c)    {return MAKE_UINT_16(REG_DPR + OPER_8_IMM() + REG_Y);}
static INLINE UINT32 EA_AX(m37710_t *c)    {UINT32 tmp = EA_A(c); if((tmp^(tmp+REG_X))&0xff00) CLK(1); return tmp + REG_X;}
static INLINE UINT32 EA_ALX(m37710_t *c)   {return EA_AL(c) + REG_X;}
static INLINE UINT32 EA_AY(m37710_t *c)    {UINT32 tmp = EA_A(c); if((tmp^(tmp+REG_X))&0xff00) CLK(1); return tmp + REG_Y;}
static INLINE UINT32 EA_DI(m37710_t *c)    {return REG_DT | OPER_16_D();}
static INLINE UINT32 EA_DLI(m37710_t *c)   {return OPER_24_D();}
static INLINE UINT32 EA_AI(m37710_t *c)    {return read_16_A(OPER_16_IMM());}
static INLINE UINT32 EA_ALI(m37710_t *c)   {return OPER_24_A();}
static INLINE UINT32 EA_DXI(m37710_t *c)   {return REG_DT | OPER_16_DX();}
static INLINE UINT32 EA_DIY(m37710_t *c)   {UINT32 tmp = REG_DT | OPER_16_D(); if((tmp^(tmp+REG_X))&0xff00) CLK(1); return tmp + REG_Y;}
static INLINE UINT32 EA_DLIY(m37710_t *c)  {return OPER_24_D() + REG_Y;}
static INLINE UINT32 EA_AXI(m37710_t *c)   {return read_16_AXI(MAKE_UINT_16(OPER_16_IMM() + REG_X));}
static INLINE UINT32 EA_S(m37710_t *c)     {return MAKE_UINT_16(REG_S + OPER_8_IMM());}
static INLINE UINT32 EA_SIY(m37710_t *c)   {return MAKE_UINT_16(read_16_SIY(REG_S + OPER_8_IMM()) + REG_Y) | REG_DT;}

#endif  /* INCLUDED_M37710CORE_H */
