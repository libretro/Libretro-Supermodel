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
 * V60Op2.h
 *
 * Based on original work by Farfetch'd and R. Belmont in MAME. Portions
 * Copyright (c) Farfetch'd and R. Belmont, used under the BSD 3-Clause
 * License: see Docs/README.txt.
 *
 * From Supermodel, ported to it from MAME (src/devices/cpu/v60/op2.hxx).
 */

#define F2END() \
   return 2 + v60.amlength1 + v60.amlength2;

#define F2LOADOPFLOAT(num)                              \
   if (v60.flag##num)                                    \
      appf = u2f(v60.reg[v60.op##num]);               \
   else                                                    \
      appf = u2f(read_dword_unaligned(&v60.program, v60.op##num));

#define F2STOREOPFLOAT(num)                              \
   if (v60.flag##num)                                    \
      v60.reg[v60.op##num] = f2u(appf);               \
   else                                                    \
      write_dword_unaligned(&v60.program, v60.op##num, f2u(appf));

static void F2DecodeFirstOperand(am_func DecodeOp1, UINT8 dim1)
{
   v60.moddim = dim1;
   v60.modm = v60.instflags & 0x40;
   v60.modadd = PC + 2;
   v60.amlength1 = DecodeOp1();
   v60.op1 = v60.amout;
   v60.flag1 = v60.amflag;
}

static void F2DecodeSecondOperand(am_func DecodeOp2, UINT8 dim2)
{
   v60.moddim = dim2;
   v60.modm = v60.instflags & 0x20;
   v60.modadd = PC + 2 + v60.amlength1;
   v60.amlength2 = DecodeOp2();
   v60.op2 = v60.amout;
   v60.flag2 = v60.amflag;
}

static void F2WriteSecondOperand(UINT8 dim2)
{
   v60.moddim = dim2;
   v60.modm = v60.instflags & 0x20;
   v60.modadd = PC + 2 + v60.amlength1;
   v60.amlength2 = WriteAM();
}

static UINT32 opCVTWS(void)
{
   float val;

   F2DecodeFirstOperand(ReadAM, 2);

   /* Convert to float */
   val = (float)(INT32)v60.op1;
   v60.modwritevalw = f2u(val);

   _OV = 0;
   _CY = (val < 0.0f);
   _S = ((v60.modwritevalw & 0x80000000) != 0);
   _Z = (val == 0.0f);

   F2WriteSecondOperand(2);
   F2END();
}

static UINT32 opCVTSW(void)
{
   float val;

   F2DecodeFirstOperand(ReadAM, 2);

   /* Apply RDI rounding control */
   val = u2f(v60.op1);
   switch (TKCW & 7)
   {
   case 0: val = to_nearest(val); break;
   case 1: val = (float)floor(val); break;
   case 2: val = (float)ceil(val); break;
   default: val = (float)(val < 0.0f ? ceil(val) : floor(val)); break;
   }

   /* Convert to UINT32 */
   v60.modwritevalw = (UINT32)(INT64)val;

   _S = ((v60.modwritevalw & 0x80000000) != 0);
   _OV = (_S && val >= 0.0f) || (!_S && val <= -1.0f);
   _Z = (v60.modwritevalw == 0);

   F2WriteSecondOperand(2);
   F2END();
}

static UINT32 opMOVFS(void)
{
   F2DecodeFirstOperand(ReadAM, 2);
   v60.modwritevalw = v60.op1;
   F2WriteSecondOperand(2);
   F2END();
}

static UINT32 opNEGFS(void)
{
   float appf;

   F2DecodeFirstOperand(ReadAM, 2);
   F2DecodeSecondOperand(ReadAMAddress, 2);

   appf = -u2f(v60.op1);

   _OV = 0;
   _CY = (appf < 0.0f);
   _S = ((f2u(appf) & 0x80000000) != 0);
   _Z = (appf == 0.0f);

   F2STOREOPFLOAT(2);
   F2END()
}

static UINT32 opABSFS(void)
{
   float appf;

   F2DecodeFirstOperand(ReadAM, 2);
   F2DecodeSecondOperand(ReadAMAddress, 2);

   appf = u2f(v60.op1);

   if (appf < 0)
      appf = -appf;

   _OV = 0;
   _CY = 0;
   _S = ((f2u(appf) & 0x80000000) != 0);
   _Z = (appf == 0.0f);

   F2STOREOPFLOAT(2);
   F2END()
}

static UINT32 opADDFS(void)
{
   UINT32 appw;
   float appf;

   F2DecodeFirstOperand(ReadAM, 2);
   F2DecodeSecondOperand(ReadAMAddress, 2);

   F2LOADOPFLOAT(2);

   appf += u2f(v60.op1);

   appw = f2u(appf);
   _OV = _CY = 0;
   _S = ((appw & 0x80000000) != 0);
   _Z = (appw == 0);

   F2STOREOPFLOAT(2);
   F2END()
}

static UINT32 opSUBFS(void)
{
   UINT32 appw;
   float appf;

   F2DecodeFirstOperand(ReadAM, 2);
   F2DecodeSecondOperand(ReadAMAddress, 2);

   F2LOADOPFLOAT(2);

   appf -= u2f(v60.op1);

   appw = f2u(appf);
   _OV = _CY = 0;
   _S = ((appw & 0x80000000) != 0);
   _Z = (appw == 0);

   F2STOREOPFLOAT(2);
   F2END()
}

static UINT32 opMULFS(void)
{
   UINT32 appw;
   float appf;

   F2DecodeFirstOperand(ReadAM, 2);
   F2DecodeSecondOperand(ReadAMAddress, 2);

   F2LOADOPFLOAT(2);

   appf *= u2f(v60.op1);

   appw = f2u(appf);
   _OV = _CY = 0;
   _S = ((appw & 0x80000000) != 0);
   _Z = (appw == 0);

   F2STOREOPFLOAT(2);
   F2END()
}

static UINT32 opDIVFS(void)
{
   UINT32 appw;
   float appf;

   F2DecodeFirstOperand(ReadAM, 2);
   F2DecodeSecondOperand(ReadAMAddress, 2);

   F2LOADOPFLOAT(2);

   appf /= u2f(v60.op1);

   appw = f2u(appf);
   _OV = _CY = 0;
   _S = ((appw & 0x80000000) != 0);
   _Z = (appw == 0);

   F2STOREOPFLOAT(2);
   F2END()
}

static UINT32 opSCLFS(void)
{
   UINT32 appw;
   float appf;

   F2DecodeFirstOperand(ReadAM, 1);
   F2DecodeSecondOperand(ReadAMAddress, 2);

   F2LOADOPFLOAT(2);

   if ((INT16)v60.op1 < 0)
      appf /= 1 << -(INT16)v60.op1;
   else
      appf *= 1 << v60.op1;

   appw = f2u(appf);
   _OV = _CY = 0;
   _S = ((appw & 0x80000000) != 0);
   _Z = (appw == 0);

   F2STOREOPFLOAT(2);
   F2END()
}

static UINT32 opCMPF(void)
{
   float appf;

   F2DecodeFirstOperand(ReadAM, 2);
   F2DecodeSecondOperand(ReadAM, 2);

   appf = u2f(v60.op2) - u2f(v60.op1);

   _Z = (appf == 0);
   _S = (appf < 0);
   _OV = 0;
   _CY = 0;

   F2END();
}

static UINT32 op5FUNHANDLED(void)
{
   fatalerror("Unhandled 5F opcode at %08x\n", PC);
   return 0;
}

static UINT32 op5CUNHANDLED(void)
{
   fatalerror("Unhandled 5C opcode at %08x\n", PC);
   return 0;
}

static const am_func Op5FTable[32] =
{
   opCVTWS,
   opCVTSW,
   op5FUNHANDLED,
   op5FUNHANDLED,
   op5FUNHANDLED,
   op5FUNHANDLED,
   op5FUNHANDLED,
   op5FUNHANDLED,
   op5FUNHANDLED,
   op5FUNHANDLED,
   op5FUNHANDLED,
   op5FUNHANDLED,
   op5FUNHANDLED,
   op5FUNHANDLED,
   op5FUNHANDLED,
   op5FUNHANDLED,
   op5FUNHANDLED,
   op5FUNHANDLED,
   op5FUNHANDLED,
   op5FUNHANDLED,
   op5FUNHANDLED,
   op5FUNHANDLED,
   op5FUNHANDLED,
   op5FUNHANDLED,
   op5FUNHANDLED,
   op5FUNHANDLED,
   op5FUNHANDLED,
   op5FUNHANDLED,
   op5FUNHANDLED,
   op5FUNHANDLED,
   op5FUNHANDLED,
   op5FUNHANDLED
};

static const am_func Op5CTable[32] =
{
   opCMPF,
   op5CUNHANDLED,
   op5CUNHANDLED,
   op5CUNHANDLED,
   op5CUNHANDLED,
   op5CUNHANDLED,
   op5CUNHANDLED,
   op5CUNHANDLED,
   opMOVFS,
   opNEGFS,
   opABSFS,
   op5CUNHANDLED,
   op5CUNHANDLED,
   op5CUNHANDLED,
   op5CUNHANDLED,
   op5CUNHANDLED,

   opSCLFS,
   op5CUNHANDLED,
   op5CUNHANDLED,
   op5CUNHANDLED,
   op5CUNHANDLED,
   op5CUNHANDLED,
   op5CUNHANDLED,
   op5CUNHANDLED,
   opADDFS,
   opSUBFS,
   opMULFS,
   opDIVFS,
   op5CUNHANDLED,
   op5CUNHANDLED,
   op5CUNHANDLED,
   op5CUNHANDLED
};

static UINT32 op5F(void)
{
   v60.instflags = OpRead8(PC + 1);
   return Op5FTable[v60.instflags & 0x1F]();
}

static UINT32 op5C(void)
{
   v60.instflags = OpRead8(PC + 1);
   return Op5CTable[v60.instflags & 0x1F]();
}
