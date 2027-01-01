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
 * V60Op7.h
 *
 * CMPC: What happens to _S flag if the strings are identical?
 *   I suppose that it will be cleared. And is it set or cleared
 *   when the first one is a substring of the second? I suppose
 *   cleared (since _S should be (src > dst))
 * MOVC: Why MOVCS does not exist in downward version?
 * SHCHDB / SHCHDH: R27 is filled with the offset from the start or from the end?
 *
 * Based on original work by Farfetch'd and R. Belmont in MAME. Portions
 * Copyright (c) Farfetch'd and R. Belmont, used under the BSD 3-Clause
 * License: see Docs/README.txt.
 *
 * From Supermodel, ported to it from MAME (src/devices/cpu/v60/op7a.hxx).
 *
 * Strange stuff:
 *   SCHC opcodes does *not* modify _Z flag as stated in V60 manual:
 *   they do the opposite (set if not found, reset if found)
 */

#define F7AEND()  \
   return v60.amlength1 + v60.amlength2 + 4;

#define F7BEND()  \
   return v60.amlength1 + v60.amlength2 + 3;

#define F7CEND()  \
   return v60.amlength1 + v60.amlength2 + 3;

/* Supermodel fix: a 32-bit field gets a full mask ((1 << 32) is undefined and gives 0 on x86) */
#define F7BCREATEBITMASK(x) \
   x = ((x) >= 32 ? 0xFFFFFFFF : ((1u << (x)) - 1))

#define F7CCREATEBITMASK(x) \
   x = ((x) >= 32 ? 0xFFFFFFFF : ((1u << (x)) - 1))

static void F7aDecodeOperands(am_func DecodeOp1, UINT8 dim1, am_func DecodeOp2, UINT8 dim2)
{
   UINT8 appb;
   /* Decode first operand */
   v60.moddim = dim1;
   v60.modm = v60.subop & 0x40;
   v60.modadd = PC + 2;
   v60.amlength1 = DecodeOp1();
   v60.flag1 = v60.amflag;
   v60.op1 = v60.amout;

   /* Decode length */
   appb = OpRead8(PC + 2 + v60.amlength1);
   if (appb & 0x80)
      v60.lenop1 = v60.reg[appb & 0x1F];
   else
      v60.lenop1 = appb;

   /* Decode second operand */
   v60.moddim = dim2;
   v60.modm = v60.subop & 0x20;
   v60.modadd = PC + 3 + v60.amlength1;
   v60.amlength2 = DecodeOp2();
   v60.flag2 = v60.amflag;
   v60.op2 = v60.amout;

   /* Decode length */
   appb = OpRead8(PC + 3 + v60.amlength1 + v60.amlength2);
   if (appb & 0x80)
      v60.lenop2 = v60.reg[appb & 0x1F];
   else
      v60.lenop2 = appb;
}

static void F7bDecodeFirstOperand(am_func DecodeOp1, UINT8 dim1)
{
   UINT8 appb;
   /* Decode first operand */
   v60.moddim = dim1;
   v60.modm = v60.subop & 0x40;
   v60.modadd = PC + 2;
   v60.amlength1 = DecodeOp1();
   v60.flag1 = v60.amflag;
   v60.op1 = v60.amout;

   /* Decode ext */
   appb = OpRead8(PC + 2 + v60.amlength1);
   if (appb & 0x80)
      v60.lenop1 = v60.reg[appb & 0x1F];
   else
      v60.lenop1 = appb;
}

static void F7bWriteSecondOperand(UINT8 dim2)
{
   v60.moddim = dim2;
   v60.modm = v60.subop & 0x20;
   v60.modadd = PC + 3 + v60.amlength1;
   v60.amlength2 = WriteAM();
}

static void F7bDecodeOperands(am_func DecodeOp1, UINT8 dim1, am_func DecodeOp2, UINT8 dim2)
{
   /* Decode first operand */
   F7bDecodeFirstOperand(DecodeOp1, dim1);
   v60.bamoffset1 = v60.bamoffset;

   /* Decode second operand */
   v60.moddim = dim2;
   v60.modm = v60.subop & 0x20;
   v60.modadd = PC + 3 + v60.amlength1;
   v60.amlength2 = DecodeOp2();
   v60.flag2 = v60.amflag;
   v60.op2 = v60.amout;
   v60.bamoffset2 = v60.bamoffset;
}

static void F7cDecodeOperands(am_func DecodeOp1, UINT8 dim1, am_func DecodeOp2, UINT8 dim2)
{
   UINT8 appb;
   /* Decode first operand */
   v60.moddim = dim1;
   v60.modm = v60.subop & 0x40;
   v60.modadd = PC + 2;
   v60.amlength1 = DecodeOp1();
   v60.flag1 = v60.amflag;
   v60.op1 = v60.amout;

   /* Decode second operand */
   v60.moddim = dim2;
   v60.modm = v60.subop & 0x20;
   v60.modadd = PC + 2 + v60.amlength1;
   v60.amlength2 = DecodeOp2();
   v60.flag2 = v60.amflag;
   v60.op2 = v60.amout;

   /* Decode ext */
   appb = OpRead8(PC + 2 + v60.amlength1 + v60.amlength2);
   if (appb & 0x80)
      v60.lenop1 = v60.reg[appb & 0x1F];
   else
      v60.lenop1 = appb;
}

#define F7CLOADOP1BYTE(appb) \
   if (v60.flag1) \
      appb = (UINT8)(v60.reg[v60.op1]&0xFF); \
   else \
      appb = read_byte(&v60.program, v60.op1);

#define F7CLOADOP2BYTE(appb) \
   if (v60.flag2) \
      appb = (UINT8)(v60.reg[v60.op2]&0xFF); \
   else \
      appb = read_byte(&v60.program, v60.op2);

#define F7CSTOREOP2BYTE() \
   if (v60.flag2) \
      SETREG8(v60.reg[v60.op2], appb); \
   else \
      write_byte(&v60.program, v60.op2, appb);

#define F7CSTOREOP2HALF() \
   if (v60.flag2) \
      SETREG16(v60.reg[v60.op2], apph); \
   else \
      write_word_unaligned(&v60.program, v60.op2, apph);

static UINT32 opCMPSTRB(UINT8 bFill, UINT8 bStop)
{
   UINT32 i, dest;
   UINT8 c1, c2;

   F7aDecodeOperands(ReadAMAddress, 0,ReadAMAddress, 0);

   /* Supermodel fix: CMPCF extends the shorter string with the filler (R26) for
    * the comparison only. MAME wrote the filler into memory past the end of it
    * and then compared like CMPC. */
   if (bFill)
   {
      dest = (v60.lenop1 > v60.lenop2 ? v60.lenop1 : v60.lenop2);
      _Z = 0;
      _S = 0;
      for (i = 0; i < dest; i++)
      {
         c1 = i < v60.lenop1 ? read_byte(&v60.program, v60.op1 + i) : (UINT8)R26;
         c2 = i < v60.lenop2 ? read_byte(&v60.program, v60.op2 + i) : (UINT8)R26;
         if (c1 != c2)
         {
            _S = (c1 > c2);
            break;
         }
      }
      R28 = v60.lenop1 + i;
      R27 = v60.lenop2 + i;
      if (i == dest)
         _Z = 1;
      F7AEND();
   }

   dest = (v60.lenop1 < v60.lenop2 ? v60.lenop1 : v60.lenop2);

   _Z = 0;
   _S = 0;
   if (bStop) _CY = 1;

   for (i = 0; i < dest; i++)
   {
      c1 = read_byte(&v60.program, v60.op1 + i);
      c2 = read_byte(&v60.program, v60.op2 + i);

      if (c1 > c2)
      {
         _S = 1;   break;
      }
      else if (c2 > c1)
      {
         _S = 0;   break;
      }

      if (bStop)
         if (c1 == (UINT8)R26 || c2 == (UINT8)R26)
         {
            _CY = 0;
            break;
         }
   }

   R28 = v60.lenop1 + i;
   R27 = v60.lenop2 + i;

   if (i == dest)
   {
      if (v60.lenop1 > v60.lenop2)
         _S = 1;
      else if (v60.lenop2 > v60.lenop1)
         _S = 0;
      else
         _Z = 1;
   }

   F7AEND();
}

static UINT32 opCMPSTRH(UINT8 bFill, UINT8 bStop)
{
   UINT32 i, dest;
   UINT16 c1, c2;

   F7aDecodeOperands(ReadAMAddress, 0,ReadAMAddress, 0);

   /* Supermodel fix: CMPCF compares with the filler, without writing it (see opCMPSTRB) */
   if (bFill)
   {
      dest = (v60.lenop1 > v60.lenop2 ? v60.lenop1 : v60.lenop2);
      _Z = 0;
      _S = 0;
      for (i = 0; i < dest; i++)
      {
         c1 = i < v60.lenop1 ? read_word_unaligned(&v60.program, v60.op1 + i * 2) : (UINT16)R26;
         c2 = i < v60.lenop2 ? read_word_unaligned(&v60.program, v60.op2 + i * 2) : (UINT16)R26;
         if (c1 != c2)
         {
            _S = (c1 > c2);
            break;
         }
      }
      R28 = v60.lenop1 + i * 2;
      R27 = v60.lenop2 + i * 2;
      if (i == dest)
         _Z = 1;
      F7AEND();
   }

   dest = (v60.lenop1 < v60.lenop2 ? v60.lenop1 : v60.lenop2);

   _Z = 0;
   _S = 0;
   if (bStop) _CY = 1;

   for (i = 0; i < dest; i++)
   {
      c1 = read_word_unaligned(&v60.program, v60.op1 + i * 2);
      c2 = read_word_unaligned(&v60.program, v60.op2 + i * 2);

      if (c1 > c2)
      {
         _S = 1;   break;
      }
      else if (c2 > c1)
      {
         _S = 0;   break;
      }

      if (bStop)
         if (c1 == (UINT16)R26 || c2 == (UINT16)R26)
         {
            _CY = 0;
            break;
         }
   }

   R28 = v60.lenop1 + i * 2;
   R27 = v60.lenop2 + i * 2;

   if (i == dest)
   {
      if (v60.lenop1 > v60.lenop2)
         _S = 1;
      else if (v60.lenop2 > v60.lenop1)
         _S = 0;
      else
         _Z = 1;
   }

   F7AEND();
}

static UINT32 opMOVSTRUB(UINT8 bFill, UINT8 bStop) /* TRUSTED (0, 0) (1, 0) */
{
   UINT32 i, dest;
   UINT8 c1;

/*  if (bStop)
 *  {
 *      int a = 1;
 *  } */

   F7aDecodeOperands(ReadAMAddress, 0,ReadAMAddress, 0);

   dest = (v60.lenop1 < v60.lenop2 ? v60.lenop1 : v60.lenop2);

   for (i = 0; i < dest; i++)
   {
      write_byte(&v60.program, v60.op2 + i,(c1 = read_byte(&v60.program, v60.op1 + i)));

      if (bStop && c1 == (UINT8)R26)
         break;
   }

   R28 = v60.op1 + i;
   R27 = v60.op2 + i;

   if (bFill && v60.lenop1 < v60.lenop2)
   {
      for (;i < v60.lenop2; i++)
         write_byte(&v60.program, v60.op2 + i,(UINT8)R26);

      R27 = v60.op2 + i;
   }

   F7AEND();
}

static UINT32 opMOVSTRDB(UINT8 bFill, UINT8 bStop)
{
   UINT32 i, dest;
   UINT8 c1;

   F7aDecodeOperands(ReadAMAddress, 0,ReadAMAddress, 0);

   dest = (v60.lenop1 < v60.lenop2 ? v60.lenop1 : v60.lenop2);

   for (i = 0; i < dest; i++)
   {
      write_byte(&v60.program, v60.op2 + (dest - i - 1),(c1 = read_byte(&v60.program, v60.op1 + (dest - i - 1))));

      if (bStop && c1 == (UINT8)R26)
         break;
   }

   R28 = v60.op1 + (v60.lenop1 - i - 1);
   R27 = v60.op2 + (v60.lenop2 - i - 1);

   if (bFill && v60.lenop1 < v60.lenop2)
   {
      for (;i < v60.lenop2; i++)
         write_byte(&v60.program, v60.op2 + dest + (v60.lenop2 - i - 1),(UINT8)R26);

      R27 = v60.op2 + (v60.lenop2 - i - 1);
   }

   F7AEND();
}

static UINT32 opMOVSTRUH(UINT8 bFill, UINT8 bStop) /* TRUSTED (0, 0) (1, 0) */
{
   UINT32 i, dest;
   UINT16 c1;

/*  if (bStop)
 *  {   int a = 1; } */

   F7aDecodeOperands(ReadAMAddress, 1,ReadAMAddress, 1);

   dest = (v60.lenop1 < v60.lenop2 ? v60.lenop1 : v60.lenop2);

   for (i = 0; i < dest; i++)
   {
      write_word_unaligned(&v60.program, v60.op2 + i * 2,(c1 = read_word_unaligned(&v60.program, v60.op1 + i * 2)));

      if (bStop && c1 == (UINT16)R26)
         break;
   }

   R28 = v60.op1 + i * 2;
   R27 = v60.op2 + i * 2;

   if (bFill && v60.lenop1 < v60.lenop2)
   {
      for (;i < v60.lenop2; i++)
         write_word_unaligned(&v60.program, v60.op2 + i * 2,(UINT16)R26);

      R27 = v60.op2 + i * 2;
   }

   F7AEND();
}

static UINT32 opMOVSTRDH(UINT8 bFill, UINT8 bStop)
{
   UINT32 i, dest;
   UINT16 c1;

/*  if (bFill | bStop)
 *  { int a = 1; } */

   F7aDecodeOperands(ReadAMAddress, 1,ReadAMAddress, 1);

/*  if (v60.lenop1 != v60.lenop2)
 *  { int a = 1; } */

   dest = (v60.lenop1 < v60.lenop2 ? v60.lenop1 : v60.lenop2);

   for (i = 0; i < dest; i++)
   {
      write_word_unaligned(&v60.program, v60.op2 + (dest - i - 1) * 2,(c1 = read_word_unaligned(&v60.program, v60.op1 + (dest - i - 1) * 2)));

      if (bStop && c1 == (UINT16)R26)
         break;
   }

   R28 = v60.op1 + (v60.lenop1 - i - 1) * 2;
   R27 = v60.op2 + (v60.lenop2 - i - 1) * 2;

   if (bFill && v60.lenop1 < v60.lenop2)
   {
      for (;i < v60.lenop2; i++)
   /* Supermodel fix: "dest +" as the byte version (MAME overwrote the copied data) */
         write_word_unaligned(&v60.program, v60.op2 + (dest + v60.lenop2 - i - 1) * 2,(UINT16)R26);

      R27 = v60.op2 + (v60.lenop2 - i - 1) * 2;
   }

   F7AEND();
}

static UINT32 opSEARCHUB(UINT8 bSearch)
{
   UINT8 appb;
   UINT32 i;

   F7bDecodeOperands(ReadAMAddress, 0,ReadAM, 0);

   for (i = 0; i < v60.lenop1; i++)
   {
      appb = (read_byte(&v60.program, v60.op1 + i) == (UINT8)v60.op2);
      if ((bSearch && appb) || (!bSearch && !appb))
         break;
   }

   R28 = v60.op1 + i;
   R27 = i;

   /* This is the opposite as stated in V60 manual... */
   if (i != v60.lenop1)
      _Z = 0;
   else
      _Z = 1;

   F7BEND();
}

static UINT32 opSEARCHUH(UINT8 bSearch)
{
   UINT8 appb;
   UINT32 i;

   F7bDecodeOperands(ReadAMAddress, 1,ReadAM, 1);

   for (i = 0; i < v60.lenop1; i++)
   {
      appb = (read_word_unaligned(&v60.program, v60.op1 + i * 2) == (UINT16)v60.op2);
      if ((bSearch && appb) || (!bSearch && !appb))
         break;
   }

   R28 = v60.op1 + i * 2;
   R27 = i;

   if (i != v60.lenop1)
      _Z = 0;
   else
      _Z = 1;

   F7BEND();
}

static UINT32 opSEARCHDB(UINT8 bSearch)
{
   UINT8 appb;
   INT32 i;

   F7bDecodeOperands(ReadAMAddress, 0,ReadAM, 0);

   for (i = v60.lenop1; i >= 0; i--)
   {
      appb = (read_byte(&v60.program, v60.op1 + i) == (UINT8)v60.op2);
      if ((bSearch && appb) || (!bSearch && !appb))
         break;
   }

   R28 = v60.op1 + i;
   R27 = i;

   /* This is the opposite as stated in V60 manual... */
   if ((UINT32)i != v60.lenop1)
      _Z = 0;
   else
      _Z = 1;

   F7BEND();
}

static UINT32 opSEARCHDH(UINT8 bSearch)
{
   UINT8 appb;
   INT32 i;

   F7bDecodeOperands(ReadAMAddress, 1,ReadAM, 1);

   for (i = v60.lenop1 - 1; i >= 0; i--)
   {
      appb = (read_word_unaligned(&v60.program, v60.op1 + i * 2) == (UINT16)v60.op2);
      if ((bSearch && appb) || (!bSearch && !appb))
         break;
   }

   R28 = v60.op1 + i * 2;
   R27 = i;

   if ((UINT32)i != v60.lenop1)
      _Z = 0;
   else
      _Z = 1;

   F7BEND();
}

static UINT32 opSCHCUB() { return opSEARCHUB(1); }
static UINT32 opSCHCUH() { return opSEARCHUH(1); }
static UINT32 opSCHCDB() { return opSEARCHDB(1); }
static UINT32 opSCHCDH() { return opSEARCHDH(1); }
static UINT32 opSKPCUB() { return opSEARCHUB(0); }
static UINT32 opSKPCUH() { return opSEARCHUH(0); }
static UINT32 opSKPCDB() { return opSEARCHDB(0); }
static UINT32 opSKPCDH() { return opSEARCHDH(0); }

static UINT32 opCMPCB() { return opCMPSTRB(0, 0); }
static UINT32 opCMPCH() { return opCMPSTRH(0, 0); }
static UINT32 opCMPCFB() { return opCMPSTRB(1, 0); }
static UINT32 opCMPCFH() { return opCMPSTRH(1, 0); }
static UINT32 opCMPCSB() { return opCMPSTRB(0, 1); }
static UINT32 opCMPCSH() { return opCMPSTRH(0, 1); }

static UINT32 opMOVCUB() { return opMOVSTRUB(0, 0); }
static UINT32 opMOVCUH() { return opMOVSTRUH(0, 0); }
static UINT32 opMOVCFUB() { return opMOVSTRUB(1, 0); }
static UINT32 opMOVCFUH() { return opMOVSTRUH(1, 0); }
static UINT32 opMOVCSUB() { return opMOVSTRUB(0, 1); }
static UINT32 opMOVCSUH() { return opMOVSTRUH(0, 1); }

static UINT32 opMOVCDB() { return opMOVSTRDB(0, 0); }
static UINT32 opMOVCDH() { return opMOVSTRDH(0, 0); }
static UINT32 opMOVCFDB() { return opMOVSTRDB(1, 0); }
static UINT32 opMOVCFDH() { return opMOVSTRDH(1, 0); }

/* TRUSTED */
static UINT32 opEXTBFZ(void)
{
   F7bDecodeFirstOperand(BitReadAM, 11);

   F7BCREATEBITMASK(v60.lenop1);

   v60.modwritevalw = (v60.op1 >> v60.bamoffset) & v60.lenop1;

   F7bWriteSecondOperand(2);

   F7BEND();
}

/* TRUSTED */
static UINT32 opEXTBFS(void)
{
   F7bDecodeFirstOperand(BitReadAM, 11);

   F7BCREATEBITMASK(v60.lenop1);

   v60.modwritevalw = (v60.op1 >> v60.bamoffset) & v60.lenop1;
   if (v60.modwritevalw & ((v60.lenop1 + 1) >> 1))
      v60.modwritevalw |= ~v60.lenop1;

   F7bWriteSecondOperand(2);

   F7BEND();
}

static UINT32 opEXTBFL(void)
{
   UINT32 appw;

   F7bDecodeFirstOperand(BitReadAM, 11);

   appw = v60.lenop1;
   F7BCREATEBITMASK(v60.lenop1);

   v60.modwritevalw = (v60.op1 >> v60.bamoffset) & v60.lenop1;
   v60.modwritevalw <<= 32 - appw;

   F7bWriteSecondOperand(2);

   F7BEND();
}

static UINT32 opSCHBS(UINT32 bSearch1)
{
   UINT32 i, data;
   UINT32 offset;

   F7bDecodeFirstOperand(BitReadAMAddress, 10);

   /* Read first UINT8 */
   v60.op1 += v60.bamoffset / 8;
   data = read_byte(&v60.program, v60.op1);
   offset = v60.bamoffset & 7;

   /* Scan bitstring */
   for (i = 0; i < v60.lenop1; i++)
   {
      /* Update the work register */
      R28 = v60.op1;

      /* There is a 0 / 1 at current offset? */
      if ((bSearch1 && (data&(1 << offset))) ||
         (!bSearch1 && !(data&(1 << offset))))
         break;

      /* Next bit please */
      offset++;
      if (offset == 8)
      {
         /* Next UINT8 please */
         offset = 0;
         v60.op1++;
         data = read_byte(&v60.program, v60.op1);
      }
   }

   /* Set zero if bit not found */
   _Z = (i == v60.lenop1);

   /* Write to destination the final offset */
   v60.modwritevalw = i;
   F7bWriteSecondOperand(2);

   F7BEND();
}

static UINT32 opSCH0BSU() { return opSCHBS(0); }
static UINT32 opSCH1BSU() { return opSCHBS(1); }

static UINT32 opINSBFR(void)
{
   UINT32 appw;
   F7cDecodeOperands(ReadAM, 2,BitReadAMAddress, 11);

   F7CCREATEBITMASK(v60.lenop1);

   v60.op2 += v60.bamoffset / 8;
   appw = read_dword_unaligned(&v60.program, v60.op2);
   v60.bamoffset &= 7;

   appw &= ~(v60.lenop1 << v60.bamoffset);
   appw |=  (v60.lenop1 & v60.op1) << v60.bamoffset;

   write_dword_unaligned(&v60.program, v60.op2, appw);

   F7CEND();
}

static UINT32 opINSBFL(void)
{
   UINT32 appw;
   F7cDecodeOperands(ReadAM, 2,BitReadAMAddress, 11);

   v60.op1 >>= (32 - v60.lenop1);

   F7CCREATEBITMASK(v60.lenop1);

   v60.op2 += v60.bamoffset / 8;
   appw = read_dword_unaligned(&v60.program, v60.op2);
   v60.bamoffset &= 7;

   appw &= ~(v60.lenop1 << v60.bamoffset);
   appw |=  (v60.lenop1 & v60.op1) << v60.bamoffset;

   write_dword_unaligned(&v60.program, v60.op2, appw);

   F7CEND();
}

static UINT32 opMOVBSD(void)
{
   UINT32 i;
   UINT8 srcdata, dstdata;

   F7bDecodeOperands(BitReadAMAddress, 10, BitReadAMAddress, 10);

/*  if (v60.lenop1 != 1)
 *  { int a = 1; } */

   v60.bamoffset1 += v60.lenop1 - 1;
   v60.bamoffset2 += v60.lenop1 - 1;

   v60.op1 += v60.bamoffset1 / 8;
   v60.op2 += v60.bamoffset2 / 8;

   v60.bamoffset1 &= 7;
   v60.bamoffset2 &= 7;

   srcdata = read_byte(&v60.program, v60.op1);
   dstdata = read_byte(&v60.program, v60.op2);

   for (i = 0; i < v60.lenop1; i++)
   {
      /* Update work registers */
      R28 = v60.op1;
      R27 = v60.op2;

      dstdata &= ~((UINT32)1 << v60.bamoffset2);
      dstdata |= ((srcdata >> v60.bamoffset1) & 1) << v60.bamoffset2;

      if (v60.bamoffset1 == 0)
      {
         v60.bamoffset1 = 8;
         v60.op1--;
         srcdata = read_byte(&v60.program, v60.op1);
      }
      if (v60.bamoffset2 == 0)
      {
         write_byte(&v60.program, v60.op2, dstdata);
         v60.bamoffset2 = 8;
         v60.op2--;
         dstdata = read_byte(&v60.program, v60.op2);
      }

      v60.bamoffset1--;
      v60.bamoffset2--;
   }

   /* Flush of the final data */
   if (v60.bamoffset2 != 7)
      write_byte(&v60.program, v60.op2, dstdata);

   F7BEND();
}

static UINT32 opMOVBSU(void)
{
   UINT32 i;
   UINT8 srcdata, dstdata;

   F7bDecodeOperands(BitReadAMAddress, 10, BitReadAMAddress, 10);

   v60.op1 += v60.bamoffset1 / 8;
   v60.op2 += v60.bamoffset2 / 8;

   v60.bamoffset1 &= 7;
   v60.bamoffset2 &= 7;

   srcdata = read_byte(&v60.program, v60.op1);
   dstdata = read_byte(&v60.program, v60.op2);

   for (i = 0; i < v60.lenop1; i++)
   {
      /* Update work registers */
      R28 = v60.op1;
      R27 = v60.op2;

      dstdata &= ~((UINT32)1 << v60.bamoffset2);
      dstdata |= ((srcdata >> v60.bamoffset1) & 1) << v60.bamoffset2;

      v60.bamoffset1++;
      v60.bamoffset2++;
      if (v60.bamoffset1 == 8)
      {
         v60.bamoffset1 = 0;
         v60.op1++;
         srcdata = read_byte(&v60.program, v60.op1);
      }
      if (v60.bamoffset2 == 8)
      {
         write_byte(&v60.program, v60.op2, dstdata);
         v60.bamoffset2 = 0;
         v60.op2++;
         dstdata = read_byte(&v60.program, v60.op2);
      }
   }

   /* Flush of the final data */
   if (v60.bamoffset2 != 0)
      write_byte(&v60.program, v60.op2, dstdata);

   F7BEND();
}

/* RADM 0x20f4b8 holds the time left */

static UINT32 opADDDC(void)
{
   UINT8 appb;
   UINT8 src, dst;

   F7cDecodeOperands(ReadAM, 0, ReadAMAddress, 0);

   if (v60.lenop1 != 0)
   {
   }

   F7CLOADOP2BYTE(appb);

   src = (UINT8)(v60.op1 >> 4) * 10 + (UINT8)(v60.op1 & 0xF);
   dst = (appb >> 4) * 10 + (appb & 0xF);

   appb = src + dst + (_CY?1:0);

   if (appb >= 100)
   {
      appb -= 100;
      _CY = 1;
   }
   else
      _CY = 0;

   /* compute z flag:
    * cleared if result non-zero or carry generated
    * unchanged otherwise */
   if (appb != 0 || _CY)
      _Z = 0;

   appb = ((appb / 10) << 4) | (appb % 10);

   F7CSTOREOP2BYTE();
   F7CEND();
}

static UINT32 opSUBDC(void)
{
   INT8 appb;
   UINT32 src, dst;

   F7cDecodeOperands(ReadAM, 0, ReadAMAddress, 0);

   if (v60.lenop1 != 0)
   {
   }

   F7CLOADOP2BYTE(appb);

   src = (UINT32)(v60.op1 >> 4) * 10 + (UINT32)(v60.op1 & 0xF);
   dst = ((appb & 0xF0) >> 4) * 10 + (appb & 0xF);

   /* Note that this APPB must be SIGNED! */
   appb = (INT32)dst - (INT32)src - (_CY?1:0);

   if (appb < 0)
   {
      appb += 100;
      _CY = 1;
   }
   else
      _CY = 0;

   /* compute z flag:
    * cleared if result non-zero or carry generated
    * unchanged otherwise */
   if (appb != 0 || _CY)
      _Z = 0;

   appb = ((appb / 10) << 4) | (appb % 10);

   F7CSTOREOP2BYTE();
   F7CEND();
}

static UINT32 opSUBRDC(void)
{
   INT8 appb;
   UINT32 src, dst;

   F7cDecodeOperands(ReadAM, 0, ReadAMAddress, 0);

   if (v60.lenop1 != 0)
   {
   }

   F7CLOADOP2BYTE(appb);

   src = (UINT32)(v60.op1 >> 4) * 10 + (UINT32)(v60.op1 & 0xF);
   dst = ((appb & 0xF0) >> 4) * 10 + (appb & 0xF);

   /* Note that this APPB must be SIGNED! */
   appb = (INT32)src - (INT32)dst - (_CY?1:0);

   if (appb < 0)
   {
      appb += 100;
      _CY = 1;
   }
   else
      _CY = 0;

   /* compute z flag:
    * cleared if result non-zero or carry generated
    * unchanged otherwise */
   if (appb != 0 || _CY)
      _Z = 0;

   appb = ((appb / 10) << 4) | (appb % 10);

   F7CSTOREOP2BYTE();
   F7CEND();
}

static UINT32 opCVTDPZ(void)
{
   UINT16 apph;

   F7cDecodeOperands(ReadAM, 0, ReadAMAddress, 1);

   apph = (UINT16)(((v60.op1 >> 4) & 0xF) | ((v60.op1 & 0xF) << 8));
   apph |= (v60.lenop1);
   apph |= (v60.lenop1 << 8);

   /* Z flag is unchanged if src is zero, cleared otherwise */
   if (v60.op1 != 0) _Z = 0;

   F7CSTOREOP2HALF();
   F7CEND();
}

static UINT32 opCVTDZP(void)
{
   UINT8 appb;
   F7cDecodeOperands(ReadAM, 1, ReadAMAddress, 0);

   if ((v60.op1 & 0xF0) != (v60.lenop1 & 0xF0) || ((v60.op1 >> 8) & 0xF0) != (v60.lenop1 & 0xF0))
   {
      /* Decimal exception */
   }

   if ((v60.op1 & 0xF) > 9 || ((v60.op1 >> 8) & 0xF) > 9)
   {
      /* Decimal exception */
   }

   appb = (UINT8)(((v60.op1 >> 8) & 0xF) | ((v60.op1 & 0xF) << 4));
   if (appb != 0) _Z = 0;

   F7CSTOREOP2BYTE();
   F7CEND();
}

static UINT32 op58UNHANDLED(void)
{
   fatalerror("Unhandled 58 opcode at PC: /%06x\n", PC);
   return 0;
}

static UINT32 op5AUNHANDLED(void)
{
   fatalerror("Unhandled 5A opcode at PC: /%06x\n", PC);
   return 0;
}

static UINT32 op5BUNHANDLED(void)
{
   fatalerror("Unhandled 5B opcode at PC: /%06x\n", PC);
   return 0;
}

static UINT32 op5DUNHANDLED(void)
{
   fatalerror("Unhandled 5D opcode at PC: /%06x\n", PC);
   return 0;
}

static UINT32 op59UNHANDLED(void)
{
   fatalerror("Unhandled 59 opcode at PC: /%06x\n", PC);
   return 0;
}

static const am_func Op59Table[32] =
{
   opADDDC,
   opSUBDC,
   opSUBRDC,
   op59UNHANDLED,
   op59UNHANDLED,
   op59UNHANDLED,
   op59UNHANDLED,
   op59UNHANDLED,
   op59UNHANDLED,
   op59UNHANDLED,
   op59UNHANDLED,
   op59UNHANDLED,
   op59UNHANDLED,
   op59UNHANDLED,
   op59UNHANDLED,
   op59UNHANDLED,
   opCVTDPZ,
   op59UNHANDLED,
   op59UNHANDLED,
   op59UNHANDLED,
   op59UNHANDLED,
   op59UNHANDLED,
   op59UNHANDLED,
   op59UNHANDLED,
   opCVTDZP,
   op59UNHANDLED,
   op59UNHANDLED,
   op59UNHANDLED,
   op59UNHANDLED,
   op59UNHANDLED,
   op59UNHANDLED,
   op59UNHANDLED
};

static const am_func Op5BTable[32] =
{
   opSCH0BSU,
   op5BUNHANDLED,
   opSCH1BSU,
      op5BUNHANDLED,
   op5BUNHANDLED,
   op5BUNHANDLED,
   op5BUNHANDLED,
   op5BUNHANDLED,
   opMOVBSU,
   opMOVBSD,
   op5BUNHANDLED,
   op5BUNHANDLED,
   op5BUNHANDLED,
   op5BUNHANDLED,
   op5BUNHANDLED,
   op5BUNHANDLED,
   op5BUNHANDLED,
   op5BUNHANDLED,
   op5BUNHANDLED,
   op5BUNHANDLED,
   op5BUNHANDLED,
   op5BUNHANDLED,
   op5BUNHANDLED,
   op5BUNHANDLED,
   op5BUNHANDLED,
   op5BUNHANDLED,
   op5BUNHANDLED,
   op5BUNHANDLED,
   op5BUNHANDLED,
   op5BUNHANDLED,
   op5BUNHANDLED,
   op5BUNHANDLED
};

static const am_func Op5DTable[32] =
{
   op5DUNHANDLED,
   op5DUNHANDLED,
   op5DUNHANDLED,
   op5DUNHANDLED,
   op5DUNHANDLED,
   op5DUNHANDLED,
   op5DUNHANDLED,
   op5DUNHANDLED,
   opEXTBFS,
   opEXTBFZ,
   opEXTBFL,
   op5DUNHANDLED,
   op5DUNHANDLED,
   op5DUNHANDLED,
   op5DUNHANDLED,
   op5DUNHANDLED,
   op5DUNHANDLED,
   op5DUNHANDLED,
   op5DUNHANDLED,
   op5DUNHANDLED,
   op5DUNHANDLED,
   op5DUNHANDLED,
   op5DUNHANDLED,
   op5DUNHANDLED,
   opINSBFR,
   opINSBFL,
   op5DUNHANDLED,
   op5DUNHANDLED,
   op5DUNHANDLED,
   op5DUNHANDLED,
   op5DUNHANDLED,
   op5DUNHANDLED
};

static const am_func Op58Table[32] =
{
   opCMPCB,
   opCMPCFB,
   opCMPCSB,
   op58UNHANDLED,
   op58UNHANDLED,
   op58UNHANDLED,
   op58UNHANDLED,
   op58UNHANDLED,
   opMOVCUB,
   opMOVCDB,
   opMOVCFUB,
   opMOVCFDB,
   opMOVCSUB,
   op58UNHANDLED,
   op58UNHANDLED,
   op58UNHANDLED,
   op58UNHANDLED,
   op58UNHANDLED,
   op58UNHANDLED,
   op58UNHANDLED,
   op58UNHANDLED,
   op58UNHANDLED,
   op58UNHANDLED,
   op58UNHANDLED,
   opSCHCUB,
   opSCHCDB,
   opSKPCUB,
   opSKPCDB,
   op58UNHANDLED,
   op58UNHANDLED,
   op58UNHANDLED,
   op58UNHANDLED
};

static const am_func Op5ATable[32] =
{
   opCMPCH,
   opCMPCFH,
   opCMPCSH,
   op5AUNHANDLED,
   op5AUNHANDLED,
   op5AUNHANDLED,
   op5AUNHANDLED,
   op5AUNHANDLED,
   opMOVCUH,
   opMOVCDH,
   opMOVCFUH,
   opMOVCFDH,
   opMOVCSUH,
   op5AUNHANDLED,
   op5AUNHANDLED,
   op5AUNHANDLED,
   op5AUNHANDLED,
   op5AUNHANDLED,
   op5AUNHANDLED,
   op5AUNHANDLED,
   op5AUNHANDLED,
   op5AUNHANDLED,
   op5AUNHANDLED,
   op5AUNHANDLED,
   opSCHCUH,
   opSCHCDH,
   opSKPCUH,
   opSKPCDH,
   op5AUNHANDLED,
   op5AUNHANDLED,
   op5AUNHANDLED,
   op5AUNHANDLED
};

static UINT32 op58(void)
{
   v60.subop = OpRead8(PC + 1);

   return Op58Table[v60.subop & 0x1F]();
}

static UINT32 op5A(void)
{
   v60.subop = OpRead8(PC + 1);

   return Op5ATable[v60.subop & 0x1F]();
}

static UINT32 op5B(void)
{
   v60.subop = OpRead8(PC + 1);

   return Op5BTable[v60.subop & 0x1F]();
}

static UINT32 op5D(void)
{
   v60.subop = OpRead8(PC + 1);

   return Op5DTable[v60.subop & 0x1F]();
}

static UINT32 op59(void)
{
   v60.subop = OpRead8(PC + 1);

   return Op59Table[v60.subop & 0x1F]();
}
