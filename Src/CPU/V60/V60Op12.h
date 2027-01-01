/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 **
 ** This file is part of Supermodel.
 **
 ** Supermodel is free software: you can redistribute it and/or modify it under
 ** the terms of the GNU General Public License as published by the Free
 ** Software Foundation, either version 3 of the License, or (at your option)
 ** any later version.
 **
 ** Supermodel is distributed in the hope that it will be useful, but WITHOUT
 ** ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 ** FOR A PARTICULAR PURPOSE.  See the GNU General Public License for more
 ** details.
 **
 ** You should have received a copy of the GNU General Public License along
 ** with Supermodel.  If not, see <http://www.gnu.org/licenses/>.
 **/

/*
 * V60Op12.h
 *
 * DIVX: the second operand should be treated as dword instead of word
 * GETATE, GETPTE and GETRA should not be used
 * UPDPSW: _CY and _OV must be cleared or unchanged? I suppose
 *   cleared, like TEST being done on the mask operand.
 * MOVT: I cannot understand exactly what happens to the result
 *   when an overflow occurs
 *
 * Based on original work by Farfetch'd and R. Belmont in MAME. Portions
 * Copyright (c) Farfetch'd and R. Belmont, used under the BSD 3-Clause
 * License: see Docs/README.txt.
 *
 * From Supermodel, ported to it from MAME (src/devices/cpu/v60/op12.hxx).
 *
 * Unimplemented opcodes:
 * ROTC, UPDATE, UPDPTE
 */

/*
 *  Macro to access data in operands decoded with ReadAMAddress()
 */

#define F12LOADOPBYTE(num)                          \
   if (v60.flag##num)                                \
      appb = (UINT8)v60.reg[v60.op##num];         \
   else                                                \
      appb = read_byte(&v60.program, v60.op##num);

#define F12LOADOPHALF(num)                          \
   if (v60.flag##num)                                \
      apph = (UINT16)v60.reg[v60.op##num];        \
   else                                                \
      apph = read_word_unaligned(&v60.program, v60.op##num);

#define F12LOADOPWORD(num)                          \
   if (v60.flag##num)                                \
      appw = v60.reg[v60.op##num];                \
   else                                                \
      appw = read_dword_unaligned(&v60.program, v60.op##num);

#define F12STOREOPBYTE(num)                         \
   if (v60.flag##num)                                \
      SETREG8(v60.reg[v60.op##num], appb);        \
   else                                                \
      write_byte(&v60.program, v60.op##num, appb);

#define F12STOREOPHALF(num)                         \
   if (v60.flag##num)                                \
      SETREG16(v60.reg[v60.op##num], apph);       \
   else                                                \
      write_word_unaligned(&v60.program, v60.op##num, apph);

#define F12STOREOPWORD(num)                         \
   if (v60.flag##num)                                \
      v60.reg[v60.op##num] = appw;                \
   else                                                \
      write_dword_unaligned(&v60.program, v60.op##num, appw);

#define F12LOADOP1BYTE()  F12LOADOPBYTE(1)
#define F12LOADOP1HALF()  F12LOADOPHALF(1)
#define F12LOADOP1WORD()  F12LOADOPWORD(1)

#define F12LOADOP2BYTE()  F12LOADOPBYTE(2)
#define F12LOADOP2HALF()  F12LOADOPHALF(2)
#define F12LOADOP2WORD()  F12LOADOPWORD(2)

#define F12STOREOP1BYTE()  F12STOREOPBYTE(1)
#define F12STOREOP1HALF()  F12STOREOPHALF(1)
#define F12STOREOP1WORD()  F12STOREOPWORD(1)

#define F12STOREOP2BYTE()  F12STOREOPBYTE(2)
#define F12STOREOP2HALF()  F12STOREOPHALF(2)
#define F12STOREOP2WORD()  F12STOREOPWORD(2)

#define F12END()                                  \
   return v60.amlength1 + v60.amlength2 + 2;

/* Decode the first operand of the instruction and prepare
 * writing to the second operand. */
static void F12DecodeFirstOperand(am_func DecodeOp1, UINT8 dim1)
{
   v60.instflags = OpRead8(PC + 1);

   /* Check if F1 or F2 */
   if (v60.instflags & 0x80)
   {
      v60.moddim = dim1;
      v60.modm = v60.instflags & 0x40;
      v60.modadd = PC + 2;
      v60.amlength1 = DecodeOp1();
      v60.op1 = v60.amout;
      v60.flag1 = v60.amflag;
   }
   else
   {
      /* Check D flag */
      if (v60.instflags & 0x20)
      {
         v60.moddim = dim1;
         v60.modm = v60.instflags & 0x40;
         v60.modadd = PC + 2;
         v60.amlength1 = DecodeOp1();
         v60.op1 = v60.amout;
         v60.flag1 = v60.amflag;
      }
      else
      {
         if (DecodeOp1 == ReadAM)
         {
            switch (dim1)
            {
            case 0:
               v60.op1 = (UINT8)v60.reg[v60.instflags & 0x1F];
               break;
            case 1:
               v60.op1 = (UINT16)v60.reg[v60.instflags & 0x1F];
               break;
            case 2:
               v60.op1 = v60.reg[v60.instflags & 0x1F];
               break;
            }

            v60.flag1 = 0;
         }
         else
         {
            v60.flag1 = 1;
            v60.op1 = v60.instflags & 0x1F;
         }

         v60.amlength1 = 0;
      }
   }
}

static void F12WriteSecondOperand(UINT8 dim2)
{
   v60.moddim = dim2;

   /* Check if F1 or F2 */
   if (v60.instflags & 0x80)
   {
      v60.modm = v60.instflags & 0x20;
      v60.modadd = PC + 2 + v60.amlength1;
      v60.moddim = dim2;
      v60.amlength2 = WriteAM();
   }
   else
   {
      /* Check D flag */
      if (v60.instflags & 0x20)
      {
         switch (dim2)
         {
         case 0:
            SETREG8(v60.reg[v60.instflags & 0x1F], v60.modwritevalb);
            break;
         case 1:
            SETREG16(v60.reg[v60.instflags & 0x1F], v60.modwritevalh);
            break;
         case 2:
            v60.reg[v60.instflags & 0x1F] = v60.modwritevalw;
            break;
         }

         v60.amlength2 = 0;
      }
      else
      {
         v60.modm = v60.instflags & 0x40;
         v60.modadd = PC + 2;
         v60.moddim = dim2;
         v60.amlength2 = WriteAM();
      }
   }
}

/* Decode both format 1 / 2 operands */
static void F12DecodeOperands(am_func DecodeOp1, UINT8 dim1, am_func DecodeOp2, UINT8 dim2)
{
   UINT8 _if12 = OpRead8(PC + 1);

   /* Check if F1 or F2 */
   if (_if12 & 0x80)
   {
      v60.moddim = dim1;
      v60.modm = _if12 & 0x40;
      v60.modadd = PC + 2;
      v60.amlength1 = DecodeOp1();
      v60.op1 = v60.amout;
      v60.flag1 = v60.amflag;

      v60.moddim = dim2;
      v60.modm = _if12 & 0x20;
      v60.modadd = PC + 2 + v60.amlength1;
      v60.amlength2 = DecodeOp2();
      v60.op2 = v60.amout;
      v60.flag2 = v60.amflag;
   }
   else
   {
      /* Check D flag */
      if (_if12 & 0x20)
      {
         if (DecodeOp2 == ReadAMAddress)
         {
            v60.op2 = _if12 & 0x1F;
            v60.flag2 = 1;
         }
         else
         {
            switch (dim2)
            {
            case 0:
               v60.op2 = (UINT8)v60.reg[_if12 & 0x1F];
               break;
            case 1:
               v60.op2 = (UINT16)v60.reg[_if12 & 0x1F];
               break;
            case 2:
               v60.op2 = v60.reg[_if12 & 0x1F];
               break;
            }
         }

         v60.amlength2 = 0;

         v60.moddim = dim1;
         v60.modm = _if12 & 0x40;
         v60.modadd = PC + 2;
         v60.amlength1 = DecodeOp1();
         v60.op1 = v60.amout;
         v60.flag1 = v60.amflag;
      }
      else
      {
         if (DecodeOp1 == ReadAMAddress)
         {
            v60.op1 = _if12 & 0x1F;
            v60.flag1 = 1;
         }
         else
         {
            switch (dim1)
            {
            case 0:
               v60.op1 = (UINT8)v60.reg[_if12 & 0x1F];
               break;
            case 1:
               v60.op1 = (UINT16)v60.reg[_if12 & 0x1F];
               break;
            case 2:
               v60.op1 = v60.reg[_if12 & 0x1F];
               break;
            }
         }
         v60.amlength1 = 0;

         v60.moddim = dim2;
         v60.modm = _if12 & 0x40;
         v60.modadd = PC + 2 + v60.amlength1;
         v60.amlength2 = DecodeOp2();
         v60.op2 = v60.amout;
         v60.flag2 = v60.amflag;
      }
   }
}

/* TRUSTED (C too!)*/
static UINT32 opADDB(void)
{
   UINT8 appb;
   F12DecodeOperands(ReadAM, 0,ReadAMAddress, 0);

   F12LOADOP2BYTE();

   ADDB(appb, (UINT8)v60.op1, 0);

   F12STOREOP2BYTE();
   F12END();
}

/* TRUSTED (C too!)*/
static UINT32 opADDH(void)
{
   UINT16 apph;
   F12DecodeOperands(ReadAM, 1,ReadAMAddress, 1);

   F12LOADOP2HALF();

   ADDW(apph, (UINT16)v60.op1, 0);

   F12STOREOP2HALF();
   F12END();
}

/* TRUSTED (C too!) */
static UINT32 opADDW(void)
{
   UINT32 appw;
   F12DecodeOperands(ReadAM, 2,ReadAMAddress, 2);

   F12LOADOP2WORD();

   ADDL(appw, (UINT32)v60.op1, 0);

   F12STOREOP2WORD();
   F12END();
}

static UINT32 opADDCB(void)
{
   UINT8 appb;
   F12DecodeOperands(ReadAM, 0,ReadAMAddress, 0);

   F12LOADOP2BYTE();

   ADDB(appb, (UINT8)v60.op1, _CY?1:0);

   F12STOREOP2BYTE();
   F12END();
}

static UINT32 opADDCH(void)
{
   UINT16 apph;
   F12DecodeOperands(ReadAM, 1,ReadAMAddress, 1);

   F12LOADOP2HALF();

   ADDW(apph, (UINT16)v60.op1, _CY?1:0);

   F12STOREOP2HALF();
   F12END();
}

static UINT32 opADDCW(void)
{
   UINT32 appw;
   F12DecodeOperands(ReadAM, 2,ReadAMAddress, 2);

   F12LOADOP2WORD();

   ADDL(appw, (UINT32)v60.op1, _CY?1:0);

   F12STOREOP2WORD();
   F12END();
}

/* TRUSTED */
static UINT32 opANDB(void)
{
   UINT8 appb;
   F12DecodeOperands(ReadAM, 0,ReadAMAddress, 0);

   F12LOADOP2BYTE();

   appb &= v60.op1;
   _OV = 0;
   _S = ((appb & 0x80) != 0);
   _Z = (appb == 0);

   F12STOREOP2BYTE();
   F12END();
}

/* TRUSTED */
static UINT32 opANDH(void)
{
   UINT16 apph;
   F12DecodeOperands(ReadAM, 1,ReadAMAddress, 1);

   F12LOADOP2HALF();

   apph &= v60.op1;
   _OV = 0;
   _S = ((apph & 0x8000) != 0);
   _Z = (apph == 0);

   F12STOREOP2HALF();
   F12END();
}

/* TRUSTED */
static UINT32 opANDW(void)
{
   UINT32 appw;
   F12DecodeOperands(ReadAM, 2,ReadAMAddress, 2);

   F12LOADOP2WORD();

   appw &= v60.op1;
   _OV = 0;
   _S = ((appw & 0x80000000) != 0);
   _Z = (appw == 0);

   F12STOREOP2WORD();
   F12END();
}

/* TRUSTED */
static UINT32 opCALL(void)
{
   F12DecodeOperands(ReadAMAddress, 0,ReadAMAddress, 2);

   SP -= 4;
   write_dword_unaligned(&v60.program, SP, AP);
   AP = v60.op2;

   SP -= 4;
   write_dword_unaligned(&v60.program, SP, PC + v60.amlength1 + v60.amlength2 + 2);
   PC = v60.op1;

   return 0;
}

static UINT32 opCHKAR(void)
{
   F12DecodeOperands(ReadAM, 0,ReadAM, 0);

   /* No MMU and memory permissions yet @@@ */
   _Z = 1;
   _CY = 0;
   _S = 0;

   F12END();
}

static UINT32 opCHKAW(void)
{
   F12DecodeOperands(ReadAM, 0,ReadAM, 0);

   /* No MMU and memory permissions yet @@@ */
   _Z = 1;
   _CY = 0;
   _S = 0;

   F12END();
}

static UINT32 opCHKAE(void)
{
   F12DecodeOperands(ReadAM, 0,ReadAM, 0);

   /* No MMU and memory permissions yet @@@ */
   _Z = 1;
   _CY = 0;
   _S = 0;

   F12END();
}

static UINT32 opCHLVL(void)
{
   UINT32 oldPSW;

   F12DecodeOperands(ReadAM, 0,ReadAM, 0);

   if (v60.op1 > 3)
   {
      fatalerror("Illegal data field on opCHLVL, PC=%x\n", PC);
      return 0;
   }

   oldPSW = v60_update_psw_for_exception(0, v60.op1);

   SP -= 4;
   write_dword_unaligned(&v60.program, SP, v60.op2);

   SP -= 4;
   write_dword_unaligned(&v60.program, SP, EXCEPTION_CODE_AND_SIZE(0x1800 + v60.op1 * 0x100, 8));

   SP -= 4;
   write_dword_unaligned(&v60.program, SP, oldPSW);

   SP -= 4;
   write_dword_unaligned(&v60.program, SP, PC + v60.amlength1 + v60.amlength2 + 2);

   PC = GETINTVECT(24 + v60.op1);

   return 0;
}

/* TRUSTED */
static UINT32 opCLR1(void)
{
   UINT32 appw;
   F12DecodeOperands(ReadAM, 2,ReadAMAddress, 2);

   F12LOADOP2WORD();

   _CY = ((appw & ((UINT32)1 << (v60.op1 & 31))) != 0);
   _Z = !(_CY);

   appw &= ~((UINT32)1 << (v60.op1 & 31));

   F12STOREOP2WORD();
   F12END();
}

/* TRUSTED (C too!) */
static UINT32 opCMPB(void)
{
   UINT8 appb;
   F12DecodeOperands(ReadAM, 0,ReadAM, 0);

   appb = (UINT8)v60.op2;
   SUBB(appb, (UINT8)v60.op1, 0);

   F12END();
}

/* TRUSTED (C too!) */
static UINT32 opCMPH(void)
{
   UINT16 apph;
   F12DecodeOperands(ReadAM, 1,ReadAM, 1);

   apph = (UINT16)v60.op2;
   SUBW(apph, (UINT16)v60.op1, 0);

   F12END();
}

/* TRUSTED (C too!)*/
static UINT32 opCMPW(void)
{
   F12DecodeOperands(ReadAM, 2,ReadAM, 2);

   SUBL(v60.op2, (UINT32)v60.op1, 0);

   F12END();
}

/* TRUSTED */
static UINT32 opDIVB(void)
{
   UINT8 appb;
   F12DecodeOperands(ReadAM, 0,ReadAMAddress, 0);
   EXEC_CLOCKS(19);

   F12LOADOP2BYTE();

   _OV = ((appb == 0x80) && (v60.op1 == 0xFF));
   if (v60.op1 && !_OV)
      appb= (INT8)appb / (INT8)v60.op1;
   _Z = (appb == 0);
   _S = ((appb & 0x80) != 0);

   F12STOREOP2BYTE();
   F12END();
}

/* TRUSTED */
static UINT32 opDIVH(void)
{
   UINT16 apph;
   F12DecodeOperands(ReadAM, 1,ReadAMAddress, 1);
   EXEC_CLOCKS(27);

   F12LOADOP2HALF();

   _OV = ((apph == 0x8000) && (v60.op1 == 0xFFFF));
   if (v60.op1 && !_OV)
      apph = (INT16)apph / (INT16)v60.op1;
   _Z = (apph == 0);
   _S = ((apph & 0x8000) != 0);

   F12STOREOP2HALF();
   F12END();
}

/* TRUSTED */
static UINT32 opDIVW(void)
{
   UINT32 appw;
   F12DecodeOperands(ReadAM, 2,ReadAMAddress, 2);
   EXEC_CLOCKS(43);

   F12LOADOP2WORD();

   _OV = ((appw == 0x80000000) && (v60.op1 == 0xFFFFFFFF));
   if (v60.op1 && !_OV)
      appw = (INT32)appw / (INT32)v60.op1;
   _Z = (appw == 0);
   _S = ((appw & 0x80000000) != 0);

   F12STOREOP2WORD();
   F12END();
}

static UINT32 opDIVX(void)
{
   INT32 a, b;
   INT64 dv;

   F12DecodeOperands(ReadAM, 2,ReadAMAddress, 3);
   EXEC_CLOCKS(43);

   if (v60.flag2)
      dv = ((UINT64)v60.reg[(v60.op2 & 0x1F) + 1] << 32) | v60.reg[v60.op2 & 0x1F];
   else
      dv = read_qword_unaligned(&v60.program, v60.op2);

   /* Supermodel fix: MAME divides unconditionally, which faults on the host
    * (crashing the emulator) for a zero divisor or INT64_MIN / -1, and writes
    * a truncated quotient when it doesn't fit. As the manual: the destination
    * is left unchanged and OV set (the zero divide trap is not emulated). */
   {
      const INT32 divisor = (INT32)v60.op1;
      INT64 q;

      if (divisor == 0 || (divisor == -1 && dv == (INT64)((UINT64)1 << 63)))
      {
         _OV = 1;
         F12END();
      }
      q = dv / divisor;
      if (q != (INT32)q)
      {
         _OV = 1;
         F12END();
      }
      _OV = 0;
   }

   a = div_64x32_rem(dv, v60.op1, &b);

   _S = ((a & 0x80000000) != 0);
   _Z = (a == 0);

   if (v60.flag2)
   {
      v60.reg[v60.op2 & 0x1F] = a;
      v60.reg[(v60.op2 & 0x1F) + 1] = b;
   }
   else
   {
      write_dword_unaligned(&v60.program, v60.op2, a);
      write_dword_unaligned(&v60.program, v60.op2 + 4, b);
   }

   F12END();
}

static UINT32 opDIVUX(void)
{
   UINT32 a, b;
   UINT64 dv;

   F12DecodeOperands(ReadAM, 2,ReadAMAddress, 3);
   EXEC_CLOCKS(43);

   if (v60.flag2)
      dv = ((UINT64)v60.reg[(v60.op2 & 0x1F) + 1] << 32) | v60.reg[v60.op2 & 0x1F];
   else
      dv = read_qword_unaligned(&v60.program, v60.op2);

   /* Supermodel fix: as DIVX, no host division by zero and no truncated quotient */
   if (v60.op1 == 0 || dv / v60.op1 > 0xFFFFFFFFu)
   {
      _OV = 1;
      F12END();
   }
   _OV = 0;

   a = divu_64x32_rem(dv, v60.op1, &b);

   _S = ((a & 0x80000000) != 0);
   _Z = (a == 0);

   if (v60.flag2)
   {
      v60.reg[v60.op2 & 0x1F] = a;
      v60.reg[(v60.op2 & 0x1F) + 1] = b;
   }
   else
   {
      write_dword_unaligned(&v60.program, v60.op2, a);
      write_dword_unaligned(&v60.program, v60.op2 + 4, b);
   }

   F12END();
}

/* TRUSTED */
static UINT32 opDIVUB(void)
{
   UINT8 appb;
   F12DecodeOperands(ReadAM, 0,ReadAMAddress, 0);
   EXEC_CLOCKS(19);

   F12LOADOP2BYTE();

   _OV = 0;
   if (v60.op1)  appb /= (UINT8)v60.op1;
   _Z = (appb == 0);
   _S = ((appb & 0x80) != 0);

   F12STOREOP2BYTE();
   F12END();
}

/* TRUSTED */
static UINT32 opDIVUH(void)
{
   UINT16 apph;
   F12DecodeOperands(ReadAM, 1,ReadAMAddress, 1);
   EXEC_CLOCKS(27);

   F12LOADOP2HALF();

   _OV = 0;
   if (v60.op1)  apph /= (UINT16)v60.op1;
   _Z = (apph == 0);
   _S = ((apph & 0x8000) != 0);

   F12STOREOP2HALF();
   F12END();
}

/* TRUSTED */
static UINT32 opDIVUW(void)
{
   UINT32 appw;
   F12DecodeOperands(ReadAM, 2,ReadAMAddress, 2);
   EXEC_CLOCKS(43);

   F12LOADOP2WORD();

   _OV = 0;
   if (v60.op1)  appw /= v60.op1;
   _Z = (appw == 0);
   _S = ((appw & 0x80000000) != 0);

   F12STOREOP2WORD();
   F12END();
}

static UINT32 opINB(void)
{
   F12DecodeFirstOperand(ReadAMAddress, 0);
   v60.modwritevalb = read_byte(&v60.io, v60.op1);

   if ( v60.stall_io )
   {
      v60.stall_io = 0;
      return 0;
   }

   F12WriteSecondOperand(0);
   F12END();
}

static UINT32 opINH(void)
{
   F12DecodeFirstOperand(ReadAMAddress, 1);
   v60.modwritevalh = read_word_unaligned(&v60.io, v60.op1);

   if ( v60.stall_io )
   {
      v60.stall_io = 0;
      return 0;
   }

   F12WriteSecondOperand(1);
   F12END();
}

static UINT32 opINW(void)
{
   F12DecodeFirstOperand(ReadAMAddress, 2);
   v60.modwritevalw = read_dword_unaligned(&v60.io, v60.op1);

   if ( v60.stall_io )
   {
      v60.stall_io = 0;
      return 0;
   }

   F12WriteSecondOperand(2);
   F12END();
}

static UINT32 opLDPR(void)
{
   F12DecodeOperands(ReadAMAddress, 2,ReadAM, 2);
   if (v60.op2 <= 28)
   {
      if (v60.flag1)
         v60.reg[v60.op2 + 36] = v60.reg[v60.op1];
      else
         v60.reg[v60.op2 + 36] = v60.op1;
   }
   else
   {
      fatalerror("Invalid operand on LDPR PC=%x\n", PC);
      return 0;
   }
   F12END();
}

static UINT32 opLDTASK(void)
{
   int i;
   F12DecodeOperands(ReadAMAddress, 2,ReadAM, 2);

   v60WritePSW(v60ReadPSW() & 0xefffffff);

   TR = v60.op2;

   TKCW = read_dword_unaligned(&v60.program, v60.op2);
   v60.op2 += 4;
   if(SYCW & 0x100) {
      L0SP = read_dword_unaligned(&v60.program, v60.op2);
      v60.op2 += 4;
   }
   if(SYCW & 0x200) {
      L1SP = read_dword_unaligned(&v60.program, v60.op2);
      v60.op2 += 4;
   }
   if(SYCW & 0x400) {
      L2SP = read_dword_unaligned(&v60.program, v60.op2);
      v60.op2 += 4;
   }
   if(SYCW & 0x800) {
      L3SP = read_dword_unaligned(&v60.program, v60.op2);
      v60.op2 += 4;
   }

   v60ReloadStack();

   /* 31 registers supported, _not_ 32 */
   for(i = 0; i < 31; i++)
      if(v60.op1 & (1 << i)) {
         v60.reg[i] = read_dword_unaligned(&v60.program, v60.op2);
         v60.op2 += 4;
      }

   /* #### Ignore the virtual addressing crap. */

   F12END();
}

/* TRUSTED */
static UINT32 opMOVD(void)
{
   UINT64 d;

   F12DecodeOperands(ReadAMAddress, 3,ReadAMAddress, 3);

   if (v60.flag1)
      d = ((UINT64)v60.reg[(v60.op1 & 0x1F) + 1] << 32) | v60.reg[v60.op1 & 0x1F];
   else
      d = read_qword_unaligned(&v60.program, v60.op1);

   if (v60.flag2)
   {
      v60.reg[v60.op2 & 0x1F] = (UINT32)d;
      v60.reg[(v60.op2 & 0x1F) + 1] = (UINT32)(d >> 32);
   }
   else
      write_qword_unaligned(&v60.program, v60.op2, d);

   F12END();
}

/* TRUSTED */
static UINT32 opMOVB(void)
{
   F12DecodeFirstOperand(ReadAM, 0);
   v60.modwritevalb = (UINT8)v60.op1;
   F12WriteSecondOperand(0);
   F12END();
}

/* TRUSTED */
static UINT32 opMOVH(void)
{
   F12DecodeFirstOperand(ReadAM, 1);
   v60.modwritevalh = (UINT16)v60.op1;
   F12WriteSecondOperand(1);
   F12END();
}

/* TRUSTED */
static UINT32 opMOVW(void)
{
   F12DecodeFirstOperand(ReadAM, 2);
   v60.modwritevalw = v60.op1;
   F12WriteSecondOperand(2);
   F12END();
}

/* TRUSTED */
static UINT32 opMOVEAB(void)
{
   F12DecodeFirstOperand(ReadAMAddress, 0);
   v60.modwritevalw = v60.op1;
   F12WriteSecondOperand(2);
   F12END();
}

/* TRUSTED */
static UINT32 opMOVEAH(void)
{
   F12DecodeFirstOperand(ReadAMAddress, 1);
   v60.modwritevalw = v60.op1;
   F12WriteSecondOperand(2);
   F12END();
}

/* TRUSTED */
static UINT32 opMOVEAW(void)
{
   F12DecodeFirstOperand(ReadAMAddress, 2);
   v60.modwritevalw = v60.op1;
   F12WriteSecondOperand(2);
   F12END();
}

/* TRUSTED */
static UINT32 opMOVSBH(void)
{
   F12DecodeFirstOperand(ReadAM, 0);
   v60.modwritevalh = (INT8)(v60.op1 & 0xFF);
   F12WriteSecondOperand(1);
   F12END();
}

/* TRUSTED */
static UINT32 opMOVSBW(void)
{
   F12DecodeFirstOperand(ReadAM, 0);
   v60.modwritevalw = (INT8)(v60.op1 & 0xFF);
   F12WriteSecondOperand(2);
   F12END();
}

/* TRUSTED */
static UINT32 opMOVSHW(void)
{
   F12DecodeFirstOperand(ReadAM, 1);
   v60.modwritevalw = (INT16)(v60.op1 & 0xFFFF);
   F12WriteSecondOperand(2);
   F12END();
}

static UINT32 opMOVTHB(void)
{
   F12DecodeFirstOperand(ReadAM, 1);
   v60.modwritevalb = (UINT8)(v60.op1 & 0xFF);

   /* Check for overflow: the truncated bits must match the sign
    *  of the result, otherwise overflow */
   if (((v60.modwritevalb & 0x80) == 0x80 && ((v60.op1 & 0xFF00) == 0xFF00)) ||
         ((v60.modwritevalb & 0x80) == 0 && ((v60.op1 & 0xFF00) == 0x0000)))
      _OV = 0;
   else
      _OV = 1;

   F12WriteSecondOperand(0);
   F12END();
}

static UINT32 opMOVTWB(void)
{
   F12DecodeFirstOperand(ReadAM, 2);
   v60.modwritevalb = (UINT8)(v60.op1 & 0xFF);

   /* Check for overflow: the truncated bits must match the sign
    *  of the result, otherwise overflow */
   if (((v60.modwritevalb & 0x80) == 0x80 && ((v60.op1 & 0xFFFFFF00) == 0xFFFFFF00)) ||
         ((v60.modwritevalb & 0x80) == 0 && ((v60.op1 & 0xFFFFFF00) == 0x00000000)))
      _OV = 0;
   else
      _OV = 1;

   F12WriteSecondOperand(0);
   F12END();
}

static UINT32 opMOVTWH(void)
{
   F12DecodeFirstOperand(ReadAM, 2);
   v60.modwritevalh = (UINT16)(v60.op1 & 0xFFFF);

   /* Check for overflow: the truncated bits must match the sign
    *  of the result, otherwise overflow */
   if (((v60.modwritevalh & 0x8000) == 0x8000 && ((v60.op1 & 0xFFFF0000) == 0xFFFF0000)) ||
         ((v60.modwritevalh & 0x8000) == 0 && ((v60.op1 & 0xFFFF0000) == 0x00000000)))
      _OV = 0;
   else
      _OV = 1;

   F12WriteSecondOperand(1);
   F12END();
}

/* TRUSTED */
static UINT32 opMOVZBH(void)
{
   F12DecodeFirstOperand(ReadAM, 0);
   v60.modwritevalh = (UINT16)v60.op1;
   F12WriteSecondOperand(1);
   F12END();
}

/* TRUSTED */
static UINT32 opMOVZBW(void)
{
   F12DecodeFirstOperand(ReadAM, 0);
   v60.modwritevalw = v60.op1;
   F12WriteSecondOperand(2);
   F12END();
}

/* TRUSTED */
static UINT32 opMOVZHW(void)
{
   F12DecodeFirstOperand(ReadAM, 1);
   v60.modwritevalw = v60.op1;
   F12WriteSecondOperand(2);
   F12END();
}

static UINT32 opMULB(void)
{
   UINT8 appb;
   UINT32 tmp;
   F12DecodeOperands(ReadAM, 0,ReadAMAddress, 0);
   EXEC_CLOCKS(11);

   F12LOADOP2BYTE();

   tmp = (INT8)appb * (INT32)(INT8)v60.op1;
   appb = tmp;
   _Z = (appb == 0);
   _S = ((appb & 0x80) != 0);
   _OV = ((INT32)tmp != (INT8)appb);   /* Supermodel fix: the signed product doesn't fit (MAME tests the unsigned high bits) */

   F12STOREOP2BYTE();
   F12END();
}

static UINT32 opMULH(void)
{
   UINT16 apph;
   UINT32 tmp;
   F12DecodeOperands(ReadAM, 1,ReadAMAddress, 1);
   EXEC_CLOCKS(15);

   F12LOADOP2HALF();

   tmp = (INT16)apph * (INT32)(INT16)v60.op1;
   apph = tmp;
   _Z = (apph == 0);
   _S = ((apph & 0x8000) != 0);
   _OV = ((INT32)tmp != (INT16)apph);   /* Supermodel fix: the signed product doesn't fit (MAME tests the unsigned high bits) */

   F12STOREOP2HALF();
   F12END();
}

static UINT32 opMULW(void)
{
   UINT32 appw;
   UINT64 tmp;
   F12DecodeOperands(ReadAM, 2,ReadAMAddress, 2);
   EXEC_CLOCKS(23);

   F12LOADOP2WORD();

   tmp = mul_32x32(appw, v60.op1);
   appw = tmp;
   _Z = (appw == 0);
   _S = ((appw & 0x80000000) != 0);
   _OV = ((INT64)tmp != (INT32)appw);   /* Supermodel fix: the signed product doesn't fit (MAME tests the unsigned high bits) */

   F12STOREOP2WORD();
   F12END();
}

static UINT32 opMULUB(void)
{
   UINT8 appb;
   UINT32 tmp;
   F12DecodeOperands(ReadAM, 0,ReadAMAddress, 0);
   EXEC_CLOCKS(11);

   F12LOADOP2BYTE();

   tmp = appb * (UINT8)v60.op1;
   appb = tmp;
   _Z = (appb == 0);
   _S = ((appb & 0x80) != 0);
   _OV = ((tmp >> 8) != 0);

   F12STOREOP2BYTE();
   F12END();
}

static UINT32 opMULUH(void)
{
   UINT16 apph;
   UINT32 tmp;
   F12DecodeOperands(ReadAM, 1,ReadAMAddress, 1);
   EXEC_CLOCKS(15);

   F12LOADOP2HALF();

   tmp = (UINT32)apph * (UINT16)v60.op1;
   apph = tmp;
   _Z = (apph == 0);
   _S = ((apph & 0x8000) != 0);
   _OV = ((tmp >> 16) != 0);

   F12STOREOP2HALF();
   F12END();
}

static UINT32 opMULUW(void)
{
   UINT32 appw;
   UINT64 tmp;
   F12DecodeOperands(ReadAM, 2,ReadAMAddress, 2);
   EXEC_CLOCKS(23);

   F12LOADOP2WORD();

   tmp = mulu_32x32(appw, v60.op1);
   appw = tmp;
   _Z = (appw == 0);
   _S = ((appw & 0x80000000) != 0);
   _OV = ((tmp >> 32) != 0);

   F12STOREOP2WORD();
   F12END();
}

/* TRUSTED  (C too!)*/
static UINT32 opNEGB(void)
{
   F12DecodeFirstOperand(ReadAM, 0);

   v60.modwritevalb = 0;
   SUBB(v60.modwritevalb, (INT8)v60.op1, 0);
   _CY = v60.modwritevalb ? 1 : 0;

   F12WriteSecondOperand(0);
   F12END();
}

/* TRUSTED  (C too!)*/
static UINT32 opNEGH(void)
{
   F12DecodeFirstOperand(ReadAM, 1);

   v60.modwritevalh = 0;
   SUBW(v60.modwritevalh, (INT16)v60.op1, 0);
   _CY = v60.modwritevalh ? 1 : 0;

   F12WriteSecondOperand(1);
   F12END();
}

/* TRUSTED  (C too!)*/
static UINT32 opNEGW(void)
{
   F12DecodeFirstOperand(ReadAM, 2);

   v60.modwritevalw = 0;
   SUBL(v60.modwritevalw, (INT32)v60.op1, 0);
   _CY = v60.modwritevalw ? 1 : 0;

   F12WriteSecondOperand(2);
   F12END();
}

/* TRUSTED */
static UINT32 opNOTB(void)
{
   F12DecodeFirstOperand(ReadAM, 0);
   v60.modwritevalb=~v60.op1;

   _OV = 0;
   _S = ((v60.modwritevalb & 0x80) != 0);
   _Z = (v60.modwritevalb == 0);

   F12WriteSecondOperand(0);
   F12END();
}

/* TRUSTED */
static UINT32 opNOTH(void)
{
   F12DecodeFirstOperand(ReadAM, 1);
   v60.modwritevalh=~v60.op1;

   _OV = 0;
   _S = ((v60.modwritevalh & 0x8000) != 0);
   _Z = (v60.modwritevalh == 0);

   F12WriteSecondOperand(1);
   F12END();
}

/* TRUSTED */
static UINT32 opNOTW(void)
{
   F12DecodeFirstOperand(ReadAM, 2);
   v60.modwritevalw=~v60.op1;

   _OV = 0;
   _S = ((v60.modwritevalw & 0x80000000) != 0);
   _Z = (v60.modwritevalw == 0);

   F12WriteSecondOperand(2);
   F12END();
}

/* TRUSTED */
static UINT32 opNOT1(void)
{
   UINT32 appw;
   F12DecodeOperands(ReadAM, 2,ReadAMAddress, 2);

   F12LOADOP2WORD();

   _CY = ((appw & ((UINT32)1 << (v60.op1 & 31))) != 0);
   _Z = !(_CY);

   if (_CY)
      appw &= ~((UINT32)1 << (v60.op1 & 31));
   else
      appw |= ((UINT32)1 << (v60.op1 & 31));

   F12STOREOP2WORD();
   F12END();
}

/* TRUSTED  (C too!)*/
static UINT32 opORB(void)
{
   UINT8 appb;
   F12DecodeOperands(ReadAM, 0,ReadAMAddress, 0);

   F12LOADOP2BYTE();

   ORB(appb, (UINT8)v60.op1);

   F12STOREOP2BYTE();
   F12END();
}

/* TRUSTED (C too!)*/
static UINT32 opORH(void)
{
   UINT16 apph;
   F12DecodeOperands(ReadAM, 1,ReadAMAddress, 1);

   F12LOADOP2HALF();

   ORW(apph, (UINT16)v60.op1);

   F12STOREOP2HALF();
   F12END();
}

/* TRUSTED (C too!) */
static UINT32 opORW(void)
{
   UINT32 appw;
   F12DecodeOperands(ReadAM, 2,ReadAMAddress, 2);

   F12LOADOP2WORD();

   ORL(appw, (UINT32)v60.op1);

   F12STOREOP2WORD();
   F12END();
}

static UINT32 opOUTB(void)
{
   F12DecodeOperands(ReadAM, 0,ReadAMAddress, 2);
   write_byte(&v60.io, v60.op2,(UINT8)v60.op1);
   F12END();
}

static UINT32 opOUTH(void)
{
   F12DecodeOperands(ReadAM, 1,ReadAMAddress, 2);
   write_word_unaligned(&v60.io, v60.op2,(UINT16)v60.op1);
   F12END();
}

static UINT32 opOUTW(void)
{
   F12DecodeOperands(ReadAM, 2,ReadAMAddress, 2);
   write_dword_unaligned(&v60.io, v60.op2, v60.op1);
   F12END();
}

static UINT32 opREMB(void)
{
   UINT8 appb;
   F12DecodeOperands(ReadAM, 0,ReadAMAddress, 0);

   F12LOADOP2BYTE();

   _OV = 0;
   if (v60.op1)
      appb= (INT8)appb % (INT8)v60.op1;
   _Z = (appb == 0);
   _S = ((appb & 0x80) != 0);

   F12STOREOP2BYTE();
   F12END();
}

static UINT32 opREMH(void)
{
   UINT16 apph;
   F12DecodeOperands(ReadAM, 1,ReadAMAddress, 1);

   F12LOADOP2HALF();

   _OV = 0;
   if (v60.op1)
      apph = (INT16)apph % (INT16)v60.op1;
   _Z = (apph == 0);
   _S = ((apph & 0x8000) != 0);

   F12STOREOP2HALF();
   F12END();
}

static UINT32 opREMW(void)
{
   UINT32 appw;
   F12DecodeOperands(ReadAM, 2,ReadAMAddress, 2);

   F12LOADOP2WORD();

   _OV = 0;
   if ((INT32)v60.op1 == -1)
      appw = 0;   /* Supermodel fix: INT_MIN % -1 faults on the host (crashing the emulator); the remainder is 0 for any value */
   else if (v60.op1)
      appw = (INT32)appw % (INT32)v60.op1;
   _Z = (appw == 0);
   _S = ((appw & 0x80000000) != 0);

   F12STOREOP2WORD();
   F12END();
}

static UINT32 opREMUB(void)
{
   UINT8 appb;
   F12DecodeOperands(ReadAM, 0,ReadAMAddress, 0);

   F12LOADOP2BYTE();

   _OV = 0;
   if (v60.op1)
      appb %= (UINT8)v60.op1;
   _Z = (appb == 0);
   _S = ((appb & 0x80) != 0);

   F12STOREOP2BYTE();
   F12END();
}

static UINT32 opREMUH(void)
{
   UINT16 apph;
   F12DecodeOperands(ReadAM, 1,ReadAMAddress, 1);

   F12LOADOP2HALF();

   _OV = 0;
   if (v60.op1)
      apph %= (UINT16)v60.op1;
   _Z = (apph == 0);
   _S = ((apph & 0x8000) != 0);

   F12STOREOP2HALF();
   F12END();
}

static UINT32 opREMUW(void)
{
   UINT32 appw;
   F12DecodeOperands(ReadAM, 2,ReadAMAddress, 2);

   F12LOADOP2WORD();

   _OV = 0;
   if (v60.op1)
      appw %= v60.op1;
   _Z = (appw == 0);
   _S = ((appw & 0x80000000) != 0);

   F12STOREOP2WORD();
   F12END();
}

/* TRUSTED */
static UINT32 opROTB(void)
{
   UINT8 appb;
   INT8 i, count;

   F12DecodeOperands(ReadAM, 0,ReadAMAddress, 0);

   F12LOADOP2BYTE();

   count = (INT8)(v60.op1 & 0xFF);
   if (count > 0)
   {
      for (i = 0;i < count;i++)
         appb = (appb << 1) | ((appb & 0x80) >> 7);

      _CY = (appb & 0x1) != 0;
   }
   else if (count < 0)
   {
      count=-count;
      for (i = 0;i < count;i++)
         appb = (appb >> 1) | ((appb & 0x1) << 7);

      _CY = (appb & 0x80) != 0;
   }
   else
      _CY = 0;

   _OV = 0;
   _S = (appb & 0x80) != 0;
   _Z = (appb == 0);

   F12STOREOP2BYTE();
   F12END();
}

/* TRUSTED */
static UINT32 opROTH(void)
{
   UINT16 apph;
   INT8 i, count;

   F12DecodeOperands(ReadAM, 0,ReadAMAddress, 1);

   F12LOADOP2HALF();

   count = (INT8)(v60.op1 & 0xFF);
   if (count > 0)
   {
      for (i = 0;i < count;i++)
         apph = (apph << 1) | ((apph & 0x8000) >> 15);

      _CY = (apph & 0x1) != 0;
   }
   else if (count < 0)
   {
      count=-count;
      for (i = 0;i < count;i++)
         apph = (apph >> 1) | ((apph & 0x1) << 15);

      _CY = (apph & 0x8000) != 0;
   }
   else
      _CY = 0;

   _OV = 0;
   _S = (apph & 0x8000) != 0;
   _Z = (apph == 0);

   F12STOREOP2HALF();
   F12END();
}

/* TRUSTED */
static UINT32 opROTW(void)
{
   UINT32 appw;
   INT8 i, count;

   F12DecodeOperands(ReadAM, 0,ReadAMAddress, 2);

   F12LOADOP2WORD();

   count = (INT8)(v60.op1 & 0xFF);
   if (count > 0)
   {
      for (i = 0;i < count;i++)
         appw = (appw << 1) | ((appw & 0x80000000) >> 31);

      _CY = (appw & 0x1) != 0;
   }
   else if (count < 0)
   {
      count=-count;
      for (i = 0;i < count;i++)
         appw = (appw >> 1) | ((appw & 0x1) << 31);

      _CY = (appw & 0x80000000) != 0;
   }
   else
      _CY = 0;

   _OV = 0;
   _S = (appw & 0x80000000) != 0;
   _Z = (appw == 0);

   F12STOREOP2WORD();
   F12END();
}

/* TRUSTED */
static UINT32 opROTCB(void)
{
   UINT8 appb;
   INT8 i, cy, count;

   F12DecodeOperands(ReadAM, 0,ReadAMAddress, 0);

   F12LOADOP2BYTE();
   NORMALIZEFLAGS();

   count = (INT8)(v60.op1 & 0xFF);
   if (count > 0)
   {
      for (i = 0;i < count;i++)
      {
         cy = _CY;
         _CY = (UINT8)((appb & 0x80) >> 7);
         appb = (appb << 1) | cy;
      }
   }
   else if (count < 0)
   {
      count=-count;
      for (i = 0;i < count;i++)
      {
         cy = _CY;
         _CY = (appb & 1);
         appb = (appb >> 1) | (cy << 7);
      }
   }
   else
      _CY = 0;

   _OV = 0;
   _S = (appb & 0x80) != 0;
   _Z = (appb == 0);

   F12STOREOP2BYTE();
   F12END();
}

/* TRUSTED */
static UINT32 opROTCH(void)
{
   UINT16 apph;
   INT8 i, cy, count;

   F12DecodeOperands(ReadAM, 0,ReadAMAddress, 1);

   F12LOADOP2HALF();
   NORMALIZEFLAGS();

   count = (INT8)(v60.op1 & 0xFF);
   if (count > 0)
   {
      for (i = 0;i < count;i++)
      {
         cy = _CY;
         _CY = (UINT8)((apph & 0x8000) >> 15);
         apph = (apph << 1) | cy;
      }
   }
   else if (count < 0)
   {
      count=-count;
      for (i = 0;i < count;i++)
      {
         cy = _CY;
         _CY = (UINT8)(apph & 1);
         apph = (apph >> 1) | ((UINT16)cy << 15);
      }
   }
   else
      _CY = 0;

   _OV = 0;
   _S = (apph & 0x8000) != 0;
   _Z = (apph == 0);

   F12STOREOP2HALF();
   F12END();
}

/* TRUSTED */
static UINT32 opROTCW(void)
{
   UINT32 appw;
   INT8 i, cy, count;

   F12DecodeOperands(ReadAM, 0,ReadAMAddress, 2);

   F12LOADOP2WORD();
   NORMALIZEFLAGS();

   count = (INT8)(v60.op1 & 0xFF);
   if (count > 0)
   {
      for (i = 0;i < count;i++)
      {
         cy = _CY;
         _CY = (UINT8)((appw & 0x80000000) >> 31);
         appw = (appw << 1) | cy;
      }
   }
   else if (count < 0)
   {
      count=-count;
      for (i = 0;i < count;i++)
      {
         cy = _CY;
         _CY = (UINT8)(appw & 1);
         appw = (appw >> 1) | ((UINT32)cy << 31);
      }
   }
   else
      _CY = 0;

   _OV = 0;
   _S = (appw & 0x80000000) != 0;
   _Z = (appw == 0);

   F12STOREOP2WORD();
   F12END();
}

static UINT32 opRVBIT(void)
{
   F12DecodeFirstOperand(ReadAM, 0);

   v60.modwritevalb = reverse_bits((UINT8)v60.op1);

   F12WriteSecondOperand(0);
   F12END();
}

/* TRUSTED */
static UINT32 opRVBYT(void)
{
   F12DecodeFirstOperand(ReadAM, 2);

   v60.modwritevalw = swapendian_int32(v60.op1);

   F12WriteSecondOperand(2);
   F12END();
}

/* TRUSTED */
static UINT32 opSET1(void)
{
   UINT32 appw;
   F12DecodeOperands(ReadAM, 2,ReadAMAddress, 2);

   F12LOADOP2WORD();

   _CY = ((appw & ((UINT32)1 << (v60.op1 & 31))) != 0);
   _Z = !(_CY);

   appw |= ((UINT32)1 << (v60.op1 & 31));

   F12STOREOP2WORD();
   F12END();
}

static UINT32 opSETF(void)
{
   F12DecodeFirstOperand(ReadAM, 0);

   /* Normalize the flags */
   NORMALIZEFLAGS();

   switch (v60.op1 & 0xF)
   {
   case 0:
      if (!_OV) v60.modwritevalb = 0;
      else v60.modwritevalb = 1;
      break;
   case 1:
      if (_OV) v60.modwritevalb = 0;
      else v60.modwritevalb = 1;
      break;
   case 2:
      if (!_CY) v60.modwritevalb = 0;
      else v60.modwritevalb = 1;
      break;
   case 3:
      if (_CY) v60.modwritevalb = 0;
      else v60.modwritevalb = 1;
      break;
   case 4:
      if (!_Z) v60.modwritevalb = 0;
      else v60.modwritevalb = 1;
      break;
   case 5:
      if (_Z) v60.modwritevalb = 0;
      else v60.modwritevalb = 1;
      break;
   case 6:
      if (!(_CY | _Z)) v60.modwritevalb = 0;
      else v60.modwritevalb = 1;
      break;
   case 7:
      if ((_CY | _Z)) v60.modwritevalb = 0;
      else v60.modwritevalb = 1;
      break;
   case 8:
      if (!_S) v60.modwritevalb = 0;
      else v60.modwritevalb = 1;
      break;
   case 9:
      if (_S) v60.modwritevalb = 0;
      else v60.modwritevalb = 1;
      break;
   case 10:
      v60.modwritevalb = 1;
      break;
   case 11:
      v60.modwritevalb = 0;
      break;
   case 12:
      if (!(_S^_OV)) v60.modwritevalb = 0;
      else v60.modwritevalb = 1;
      break;
   case 13:
      if ((_S^_OV)) v60.modwritevalb = 0;
      else v60.modwritevalb = 1;
      break;
   case 14:
      if (!((_S^_OV)|_Z)) v60.modwritevalb = 0;
      else v60.modwritevalb = 1;
      break;
   case 15:
      if (((_S^_OV)|_Z)) v60.modwritevalb = 0;
      else v60.modwritevalb = 1;
      break;
   }

   F12WriteSecondOperand(0);

   F12END();
}

/*
#define SHIFTLEFT_OY(val, count, bitsize) \
{\
    UINT32 tmp = ((val) >> (bitsize - 1)) & 1; \
    tmp <<= count; \
    tmp -= 1; \
    tmp <<= (bitsize - (count)); \
    _OV = (((val) & tmp) != tmp); \
    _CY = (((val) & (1 << (count - 1))) != 0); \
}
*/

/* Shifts that can be by more bits than there are, which C does not have */
static INLINE UINT64 shift_left(UINT64 value, int count)
{
   return count > 63 ? 0 : value << count;
}

static INLINE UINT64 shift_right(UINT64 value, int count)
{
   return count > 63 ? 0 : value >> count;
}

/* During the shift, the overflow is set if the sign bit changes at any point during the shift */
#define SHIFTLEFT_OV(val, count, bitsize) \
{\
   const int most   = count < bitsize ? count : bitsize; \
   const UINT32 tmp = (UINT32)(shift_left(1, most) - 1) << (bitsize - most); \
   if (((val) >> (bitsize - 1)) & 1) \
      _OV = (((val) & tmp) != tmp); \
   else \
      _OV = (((val) & tmp) != 0); \
}

#define SHIFTLEFT_CY(val, count, bitsize) \
   _CY = (UINT8)(count > bitsize ? 0 : ((val) >> (bitsize - count)) & 1);

#define SHIFTARITHMETICRIGHT_OV(val, count, bitsize) \
   _OV = 0;

#define SHIFTARITHMETICRIGHT_CY(val, count, bitsize) \
   _CY = (UINT8)(shift_right(val, count - 1) & 1);

static UINT32 opSHAB(void)
{
   UINT8 appb;
   INT8 count;

   F12DecodeOperands(ReadAM, 0,ReadAMAddress, 0);

   F12LOADOP2BYTE();

   count = (INT8)(v60.op1 & 0xFF);

   /* Special case: destination unchanged, flags set */
   if (count == 0)
   {
      _CY = _OV = 0;
      SetSZPF_Byte(appb);
   }
   else if (count > 0)
   {
      SHIFTLEFT_OV(appb, count, 8);

      /* @@@ Undefined what happens to CY when count >= bitsize */
      SHIFTLEFT_CY(appb, count, 8);

      /* do the actual shift... */
      if (count >= 8)
         appb = 0;
      else
         appb <<= count;

      /* and set zero and sign */
      SetSZPF_Byte(appb);
   }
   else
   {
      count = -count;

      SHIFTARITHMETICRIGHT_OV(appb, count, 8);
      SHIFTARITHMETICRIGHT_CY(appb, count, 8);

      if (count >= 8)
         appb = (appb & 0x80) ? 0xFF : 0;
      else
         appb = ((INT8)appb) >> count;

      SetSZPF_Byte(appb);
   }

/*  osd_printf_debug("SHAB: %x _CY: %d _Z: %d _OV: %d _S: %d\n", appb, _CY, _Z, _OV, _S); */

   F12STOREOP2BYTE();
   F12END();
}

static UINT32 opSHAH(void)
{
   UINT16 apph;
   INT8 count;

   F12DecodeOperands(ReadAM, 0,ReadAMAddress, 1);

   F12LOADOP2HALF();

   count = (INT8)(v60.op1 & 0xFF);

   /* Special case: destination unchanged, flags set */
   if (count == 0)
   {
      _CY = _OV = 0;
      SetSZPF_Word(apph);
   }
   else if (count > 0)
   {
      SHIFTLEFT_OV(apph, count, 16);

      /* @@@ Undefined what happens to CY when count >= bitsize */
      SHIFTLEFT_CY(apph, count, 16);

      /* do the actual shift... */
      if (count >= 16)
         apph = 0;
      else
         apph <<= count;

      /* and set zero and sign */
      SetSZPF_Word(apph);
   }
   else
   {
      count = -count;

      SHIFTARITHMETICRIGHT_OV(apph, count, 16);
      SHIFTARITHMETICRIGHT_CY(apph, count, 16);

      if (count >= 16)
         apph = (apph & 0x8000) ? 0xFFFF : 0;
      else
         apph = ((INT16)apph) >> count;

      SetSZPF_Word(apph);
   }

/*  osd_printf_debug("SHAH: %x >> %d = %x _CY: %d _Z: %d _OV: %d _S: %d\n", oldval, count, apph, _CY, _Z, _OV, _S); */

   F12STOREOP2HALF();
   F12END();
}

static UINT32 opSHAW(void)
{
   UINT32 appw;
   INT8 count;

   F12DecodeOperands(ReadAM, 0,ReadAMAddress, 2);
   EXEC_CLOCKS(17);

   F12LOADOP2WORD();

   count = (INT8)(v60.op1 & 0xFF);

   /* Special case: destination unchanged, flags set */
   if (count == 0)
   {
      _CY = _OV = 0;
      SetSZPF_Long(appw);
   }
   else if (count > 0)
   {
      SHIFTLEFT_OV(appw, count, 32);

      /* @@@ Undefined what happens to CY when count >= bitsize */
      SHIFTLEFT_CY(appw, count, 32);

      /* do the actual shift... */
      if (count >= 32)
         appw = 0;
      else
         appw <<= count;

      /* and set zero and sign */
      SetSZPF_Long(appw);
   }
   else
   {
      count = -count;

      SHIFTARITHMETICRIGHT_OV(appw, count, 32);
      SHIFTARITHMETICRIGHT_CY(appw, count, 32);

      if (count >= 32)
         appw = (appw & 0x80000000) ? 0xFFFFFFFF : 0;
      else
         appw = ((INT32)appw) >> count;

      SetSZPF_Long(appw);
   }

/*  osd_printf_debug("SHAW: %x >> %d = %x _CY: %d _Z: %d _OV: %d _S: %d\n", oldval, count, appw, _CY, _Z, _OV, _S); */

   F12STOREOP2WORD();
   F12END();
}

/* TRUSTED */
static UINT32 opSHLB(void)
{
   UINT8 appb;
   INT8 count;
   UINT32 tmp;

   F12DecodeOperands(ReadAM, 0,ReadAMAddress, 0);

   F12LOADOP2BYTE();

   count = (INT8)(v60.op1 & 0xFF);
   if (count > 0)
   {
      /* left shift flags:
       * carry gets the last bit shifted out,
       * overflow is always CLEARed */

      _OV = 0;  /* default to no overflow */

      /* now handle carry */
      tmp = appb & 0xff;
      tmp = (UINT32)shift_left(tmp, count);
      SetCFB(tmp);    /* set carry properly */

      /* do the actual shift... */
      appb = (UINT8)shift_left(appb, count);

      /* and set zero and sign */
      SetSZPF_Byte(appb);
   }
   else
   {
      if (count == 0)
      {
         /* special case: clear carry and overflow, do nothing else */
         _CY = _OV = 0;
         SetSZPF_Byte(appb); /* doc. is unclear if this is true... */
      }
      else
      {
         /* right shift flags:
          * carry = last bit shifted out
          * overflow always cleared */
         tmp = appb & 0xff;
         tmp = (UINT32)shift_right(tmp, -count - 1);
         _CY = (UINT8)(tmp & 0x1);
         _OV = 0;

         appb = (UINT8)shift_right(appb, -count);
         SetSZPF_Byte(appb);
      }
   }

/*  osd_printf_debug("SHLB: %x _CY: %d _Z: %d _OV: %d _S: %d\n", appb, _CY, _Z, _OV, _S); */

   F12STOREOP2BYTE();
   F12END();
}

/* TRUSTED */
static UINT32 opSHLH(void)
{
   UINT16 apph;
   INT8 count;
   UINT32 tmp;

   F12DecodeOperands(ReadAM, 0,ReadAMAddress, 1);

   F12LOADOP2HALF();

   count = (INT8)(v60.op1 & 0xFF);
/*  osd_printf_debug("apph: %x count: %d  ", apph, count); */
   if (count > 0)
   {
      /* left shift flags:
       * carry gets the last bit shifted out,
       * overflow is always CLEARed */

      _OV = 0;

      /* now handle carry */
      tmp = apph & 0xffff;
      tmp = (UINT32)shift_left(tmp, count);
      SetCFW(tmp);    /* set carry properly */

      /* do the actual shift... */
      apph = (UINT16)shift_left(apph, count);

      /* and set zero and sign */
      SetSZPF_Word(apph);
   }
   else
   {
      if (count == 0)
      {
         /* special case: clear carry and overflow, do nothing else */
         _CY = _OV = 0;
         SetSZPF_Word(apph); /* doc. is unclear if this is true... */
      }
      else
      {
         /* right shift flags:
          * carry = last bit shifted out
          * overflow always cleared */
         tmp = apph & 0xffff;
         tmp = (UINT32)shift_right(tmp, -count - 1);
         _CY = (UINT8)(tmp & 0x1);
         _OV = 0;

         apph = (UINT16)shift_right(apph, -count);
         SetSZPF_Word(apph);
      }
   }

/*  osd_printf_debug("SHLH: %x _CY: %d _Z: %d _OV: %d _S: %d\n", apph, _CY, _Z, _OV, _S); */

   F12STOREOP2HALF();
   F12END();
}

/* TRUSTED */
static UINT32 opSHLW(void)
{
   UINT32 appw;
   INT8 count;
   UINT64 tmp;

   F12DecodeOperands(ReadAM, 0,ReadAMAddress, 2);

   F12LOADOP2WORD();

   count = (INT8)(v60.op1 & 0xFF);
   if (count > 0)
   {
      /* left shift flags:
       * carry gets the last bit shifted out,
       * overflow is always CLEARed */

      _OV = 0;

      /* now handle carry */
      tmp = appw & 0xffffffff;
      tmp = shift_left(tmp, count);
      SetCFL(tmp);    /* set carry properly */

      /* do the actual shift... */
      appw = (UINT32)shift_left(appw, count);

      /* and set zero and sign */
      SetSZPF_Long(appw);
   }
   else
   {
      if (count == 0)
      {
         /* special case: clear carry and overflow, do nothing else */
         _CY = _OV = 0;
         SetSZPF_Long(appw); /* doc. is unclear if this is true... */
      }
      else
      {
         /* right shift flags:
          * carry = last bit shifted out
          * overflow always cleared */
         tmp = (UINT64)(appw & 0xffffffff);
         tmp = shift_right(tmp, -count - 1);
         _CY = (UINT8)(tmp & 0x1);
         _OV = 0;

         appw = (UINT32)shift_right(appw, -count);
         SetSZPF_Long(appw);
      }
   }

   /*osd_printf_debug("SHLW: %x _CY: %d _Z: %d _OV: %d _S: %d\n", appw, _CY, _Z, _OV, _S); */

   F12STOREOP2WORD();
   F12END();
}

static UINT32 opSTPR(void)
{
   F12DecodeFirstOperand(ReadAM, 2);
   if (v60.op1 <= 28)
      v60.modwritevalw = v60.reg[v60.op1 + 36];
   else
   {
      fatalerror("Invalid operand on STPR PC=%x\n", PC);
      return 0;
   }
   F12WriteSecondOperand(2);
   F12END();
}

/* TRUSTED (C too!) */
static UINT32 opSUBB(void)
{
   UINT8 appb;
   F12DecodeOperands(ReadAM, 0,ReadAMAddress, 0);

   F12LOADOP2BYTE();

   SUBB(appb, (UINT8)v60.op1, 0);

   F12STOREOP2BYTE();
   F12END();
}

/* TRUSTED (C too!) */
static UINT32 opSUBH(void)
{
   UINT16 apph;
   F12DecodeOperands(ReadAM, 1,ReadAMAddress, 1);

   F12LOADOP2HALF();

   SUBW(apph, (UINT16)v60.op1, 0);

   F12STOREOP2HALF();
   F12END();
}

/* TRUSTED (C too!) */
static UINT32 opSUBW(void)
{
   UINT32 appw;
   F12DecodeOperands(ReadAM, 2,ReadAMAddress, 2);

   F12LOADOP2WORD();

   SUBL(appw, (UINT32)v60.op1, 0);

   F12STOREOP2WORD();
   F12END();
}

static UINT32 opSUBCB(void)
{
   UINT8 appb;
   F12DecodeOperands(ReadAM, 0,ReadAMAddress, 0);

   F12LOADOP2BYTE();

   SUBB(appb, (UINT8)v60.op1, _CY?1:0);

   F12STOREOP2BYTE();
   F12END();
}

static UINT32 opSUBCH(void)
{
   UINT16 apph;
   F12DecodeOperands(ReadAM, 1,ReadAMAddress, 1);

   F12LOADOP2HALF();

   SUBW(apph, (UINT16)v60.op1, _CY?1:0);

   F12STOREOP2HALF();
   F12END();
}

static UINT32 opSUBCW(void)
{
   UINT32 appw;
   F12DecodeOperands(ReadAM, 2,ReadAMAddress, 2);

   F12LOADOP2WORD();

   SUBL(appw, (UINT32)v60.op1, _CY?1:0);

   F12STOREOP2WORD();
   F12END();
}

static UINT32 opTEST1(void)
{
   F12DecodeOperands(ReadAM, 2,ReadAM, 2);

   _CY = ((v60.op2 & ((UINT32)1 << (v60.op1 & 31))) != 0);
   _Z = !(_CY);

   F12END();
}

static UINT32 opUPDPSWW(void)
{
   F12DecodeOperands(ReadAM, 2,ReadAM, 2);

   /* can only modify condition code and control fields */
   v60.op2 &= 0xFFFFFF;
   v60.op1 &= 0xFFFFFF;
   v60WritePSW((v60ReadPSW() & (~v60.op2)) | (v60.op1 & v60.op2));

   F12END();
}

static UINT32 opUPDPSWH(void)
{
   F12DecodeOperands(ReadAM, 2,ReadAM, 2);

   /* can only modify condition code fields */
   v60.op2 &= 0xFFFF;
   v60.op1 &= 0xFFFF;
   v60WritePSW((v60ReadPSW() & (~v60.op2)) | (v60.op1 & v60.op2));

   F12END();
}

/* TRUSTED */
static UINT32 opXCHB(void)
{
   UINT8 appb, temp;

   F12DecodeOperands(ReadAMAddress, 0,ReadAMAddress, 0);

   F12LOADOP1BYTE();
   temp = appb;
   F12LOADOP2BYTE();
   F12STOREOP1BYTE();
   appb = temp;
   F12STOREOP2BYTE();

   F12END()
}

/* TRUSTED */
static UINT32 opXCHH(void)
{
   UINT16 apph, temp;

   F12DecodeOperands(ReadAMAddress, 1,ReadAMAddress, 1);

   F12LOADOP1HALF();
   temp = apph;
   F12LOADOP2HALF();
   F12STOREOP1HALF();
   apph = temp;
   F12STOREOP2HALF();

   F12END()
}

/* TRUSTED */
static UINT32 opXCHW(void)
{
   UINT32 appw, temp;

   F12DecodeOperands(ReadAMAddress, 2,ReadAMAddress, 2);

   F12LOADOP1WORD();
   temp = appw;
   F12LOADOP2WORD();
   F12STOREOP1WORD();
   appw = temp;
   F12STOREOP2WORD();

   F12END()
}

/* TRUSTED (C too!) */
static UINT32 opXORB(void)
{
   UINT8 appb;
   F12DecodeOperands(ReadAM, 0,ReadAMAddress, 0);

   F12LOADOP2BYTE();

   XORB(appb, (UINT8)v60.op1);

   F12STOREOP2BYTE();
   F12END();
}

/* TRUSTED (C too!) */
static UINT32 opXORH(void)
{
   UINT16 apph;
   F12DecodeOperands(ReadAM, 1,ReadAMAddress, 1);

   F12LOADOP2HALF();

   XORW(apph, (UINT16)v60.op1);

   F12STOREOP2HALF();
   F12END();
}

/* TRUSTED (C too!) */
static UINT32 opXORW(void)
{
   UINT32 appw;
   F12DecodeOperands(ReadAM, 2,ReadAMAddress, 2);

   F12LOADOP2WORD();

   XORL(appw, (UINT32)v60.op1);

   F12STOREOP2WORD();
   F12END();
}

static UINT32 opMULX(void)
{
   INT32 a, b;
   INT64 res;

   F12DecodeOperands(ReadAM, 2,ReadAMAddress, 3);
   EXEC_CLOCKS(23);

   if (v60.flag2)
   {
      a = v60.reg[v60.op2 & 0x1F];
   }
   else
   {
      a = read_dword_unaligned(&v60.program, v60.op2);
   }

   res = mul_32x32(a, v60.op1);

   b = (INT32)((res >> 32)&0xffffffff);
   a = (INT32)(res & 0xffffffff);

   _S = ((b & 0x80000000) != 0);
   _Z = (a == 0 && b == 0);

   if (v60.flag2)
   {
      v60.reg[v60.op2 & 0x1F] = a;
      v60.reg[(v60.op2 & 0x1F) + 1] = b;
   }
   else
      write_qword_unaligned(&v60.program, v60.op2, res);

   F12END();
}

static UINT32 opMULUX(void)
{
   INT32 a, b;
   UINT64 res;

   F12DecodeOperands(ReadAM, 2,ReadAMAddress, 3);
   EXEC_CLOCKS(23);

   if (v60.flag2)
   {
      a = v60.reg[v60.op2 & 0x1F];
   }
   else
   {
      a = read_dword_unaligned(&v60.program, v60.op2);
   }

   res = mulu_32x32(a, v60.op1);
   b = (INT32)((res >> 32)&0xffffffff);
   a = (INT32)(res & 0xffffffff);

   _S = ((b & 0x80000000) != 0);
   _Z = (a == 0 && b == 0);

   if (v60.flag2)
   {
      v60.reg[v60.op2 & 0x1F] = a;
      v60.reg[(v60.op2 & 0x1F) + 1] = b;
   }
   else
      write_qword_unaligned(&v60.program, v60.op2, res);

   F12END();
}
