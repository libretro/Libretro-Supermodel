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
 * V60Address.h
 *
 * Based on original work by Farfetch'd and R. Belmont in MAME. Portions
 * Copyright (c) Farfetch'd and R. Belmont, used under the BSD 3-Clause
 * License: see Docs/README.txt.
 *
 * From Supermodel, ported to it from MAME (src/devices/cpu/v60/am2.hxx).
 */

/* AM2 Functions (for ReadAMAddress) */

static UINT32 am2Register(void)
{
   v60.amflag = 1;
   v60.amout = v60.modval & 0x1F;
   return 1;
}

static UINT32 am2RegisterIndirect(void)
{
   v60.amflag = 0;
   v60.amout = v60.reg[v60.modval & 0x1F];
   return 1;
}

static UINT32 bam2RegisterIndirect(void)
{
   v60.amflag = 0;
   v60.amout = v60.reg[v60.modval & 0x1F];
   v60.bamoffset = 0;
   return 1;
}

static UINT32 am2RegisterIndirectIndexed(void)
{
   v60.amflag = 0;

   switch (v60.moddim)
   {
   case 0:
      v60.amout = v60.reg[v60.modval2 & 0x1F] + v60.reg[v60.modval & 0x1F];
      break;
   case 1:
      v60.amout = v60.reg[v60.modval2 & 0x1F] + v60.reg[v60.modval & 0x1F] * 2;
      break;
   case 2:
      v60.amout = v60.reg[v60.modval2 & 0x1F] + v60.reg[v60.modval & 0x1F] * 4;
      break;
   case 3:
      v60.amout = v60.reg[v60.modval2 & 0x1F] + v60.reg[v60.modval & 0x1F] * 8;
      break;
   }

   return 2;
}

static UINT32 bam2RegisterIndirectIndexed(void)
{
   v60.amflag = 0;
   v60.amout = v60.reg[v60.modval2 & 0x1F];
   v60.bamoffset = v60.reg[v60.modval & 0x1F];
   return 2;
}

static UINT32 am2Autoincrement(void)
{
   v60.amflag = 0;
   v60.amout = v60.reg[v60.modval & 0x1F];

   switch (v60.moddim)
   {
   case 0:
      v60.reg[v60.modval & 0x1F] += 1;
      break;
   case 1:
      v60.reg[v60.modval & 0x1F] += 2;
      break;
   case 2:
      v60.reg[v60.modval & 0x1F] += 4;
      break;
   case 3:
      v60.reg[v60.modval & 0x1F] += 8;
      break;
   }

   return 1;
}

static UINT32 bam2Autoincrement(void)
{
   v60.amflag = 0;
   v60.amout = v60.reg[v60.modval & 0x1F];
   v60.bamoffset = 0;

   switch (v60.moddim)
   {
   case 10:
      v60.reg[v60.modval & 0x1F] +=1;
      break;
   case 11:
      v60.reg[v60.modval & 0x1F] +=4;
      break;
   default:
      fatalerror("CPU - AM2 - 7 (t0 PC=%x)\n", PC);
      return 0;
      break;
   }

   return 1;
}

static UINT32 am2Autodecrement(void)
{
   v60.amflag = 0;

   switch (v60.moddim)
   {
   case 0:
      v60.reg[v60.modval & 0x1F] -= 1;
      break;
   case 1:
      v60.reg[v60.modval & 0x1F] -= 2;
      break;
   case 2:
      v60.reg[v60.modval & 0x1F] -= 4;
      break;
   case 3:
      v60.reg[v60.modval & 0x1F] -= 8;
      break;
   }

   v60.amout = v60.reg[v60.modval & 0x1F];
   return 1;
}

static UINT32 bam2Autodecrement(void)
{
   v60.amflag = 0;
   v60.bamoffset = 0;

   switch (v60.moddim)
   {
   case 10:
      v60.reg[v60.modval & 0x1F]-=1;
      break;
   case 11:
      v60.reg[v60.modval & 0x1F]-=4;
      break;
   default:
      fatalerror("CPU - BAM2 - 7 (PC=%06x)\n", PC);
      return 0;
      break;
   }

   v60.amout = v60.reg[v60.modval & 0x1F];
   return 1;
}

static UINT32 am2Displacement8(void)
{
   v60.amflag = 0;
   v60.amout = v60.reg[v60.modval & 0x1F] + (INT8)OpRead8(v60.modadd + 1);

   return 2;
}

static UINT32 bam2Displacement8(void)
{
   v60.amflag = 0;
   v60.amout = v60.reg[v60.modval & 0x1F];
   v60.bamoffset = (INT8)OpRead8(v60.modadd + 1);

   return 2;
}

static UINT32 am2Displacement16(void)
{
   v60.amflag = 0;
   v60.amout = v60.reg[v60.modval & 0x1F] + (INT16)OpRead16(v60.modadd + 1);

   return 3;
}

static UINT32 bam2Displacement16(void)
{
   v60.amflag = 0;
   v60.amout = v60.reg[v60.modval & 0x1F];
   v60.bamoffset = (INT16)OpRead16(v60.modadd + 1);

   return 3;
}

static UINT32 am2Displacement32(void)
{
   v60.amflag = 0;
   v60.amout = v60.reg[v60.modval & 0x1F] + OpRead32(v60.modadd + 1);

   return 5;
}

static UINT32 bam2Displacement32(void)
{
   v60.amflag = 0;
   v60.amout = v60.reg[v60.modval & 0x1F];
   v60.bamoffset = OpRead32(v60.modadd + 1);

   return 5;
}

static UINT32 am2DisplacementIndexed8(void)
{
   v60.amflag = 0;

   switch (v60.moddim)
   {
   case 0:
      v60.amout = v60.reg[v60.modval2 & 0x1F] + (INT8)OpRead8(v60.modadd + 2) + v60.reg[v60.modval & 0x1F];
      break;
   case 1:
      v60.amout = v60.reg[v60.modval2 & 0x1F] + (INT8)OpRead8(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 2;
      break;
   case 2:
      v60.amout = v60.reg[v60.modval2 & 0x1F] + (INT8)OpRead8(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 4;
      break;
   case 3:
      v60.amout = v60.reg[v60.modval2 & 0x1F] + (INT8)OpRead8(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 8;
      break;
   }

   return 3;
}

static UINT32 bam2DisplacementIndexed8(void)
{
   v60.amflag = 0;
   v60.amout = v60.reg[v60.modval2 & 0x1F] + (INT8)OpRead8(v60.modadd + 2);
   v60.bamoffset = v60.reg[v60.modval & 0x1F];

   return 3;
}

static UINT32 am2DisplacementIndexed16(void)
{
   v60.amflag = 0;

   switch (v60.moddim)
   {
   case 0:
      v60.amout = v60.reg[v60.modval2 & 0x1F] + (INT16)OpRead16(v60.modadd + 2) + v60.reg[v60.modval & 0x1F];
      break;
   case 1:
      v60.amout = v60.reg[v60.modval2 & 0x1F] + (INT16)OpRead16(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 2;
      break;
   case 2:
      v60.amout = v60.reg[v60.modval2 & 0x1F] + (INT16)OpRead16(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 4;
      break;
   case 3:
      v60.amout = v60.reg[v60.modval2 & 0x1F] + (INT16)OpRead16(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 8;
      break;
   }

   return 4;
}

static UINT32 bam2DisplacementIndexed16(void)
{
   v60.amflag = 0;
   v60.amout = v60.reg[v60.modval2 & 0x1F] + (INT16)OpRead16(v60.modadd + 2);
   v60.bamoffset = v60.reg[v60.modval & 0x1F];

   return 4;
}

static UINT32 am2DisplacementIndexed32(void)
{
   v60.amflag = 0;

   switch (v60.moddim)
   {
   case 0:
      v60.amout = v60.reg[v60.modval2 & 0x1F] + OpRead32(v60.modadd + 2) + v60.reg[v60.modval & 0x1F];
      break;
   case 1:
      v60.amout = v60.reg[v60.modval2 & 0x1F] + OpRead32(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 2;
      break;
   case 2:
      v60.amout = v60.reg[v60.modval2 & 0x1F] + OpRead32(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 4;
      break;
   case 3:
      v60.amout = v60.reg[v60.modval2 & 0x1F] + OpRead32(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 8;
      break;
   }

   return 6;
}

static UINT32 bam2DisplacementIndexed32(void)
{
   v60.amflag = 0;
   v60.amout = v60.reg[v60.modval2 & 0x1F] + OpRead32(v60.modadd + 2);
   v60.bamoffset = v60.reg[v60.modval & 0x1F];

   return 6;
}

static UINT32 am2PCDisplacement8(void)
{
   v60.amflag = 0;
   v60.amout = PC + (INT8)OpRead8(v60.modadd + 1);

   return 2;
}

static UINT32 bam2PCDisplacement8(void)
{
   v60.amflag = 0;
   v60.amout = PC;
   v60.bamoffset = (INT8)OpRead8(v60.modadd + 1);

   return 2;
}

static UINT32 am2PCDisplacement16(void)
{
   v60.amflag = 0;
   v60.amout = PC + (INT16)OpRead16(v60.modadd + 1);

   return 3;
}

static UINT32 bam2PCDisplacement16(void)
{
   v60.amflag = 0;
   v60.amout = PC;
   v60.bamoffset = (INT16)OpRead16(v60.modadd + 1);

   return 3;
}

static UINT32 am2PCDisplacement32(void)
{
   v60.amflag = 0;
   v60.amout = PC + OpRead32(v60.modadd + 1);

   return 5;
}

static UINT32 bam2PCDisplacement32(void)
{
   v60.amflag = 0;
   v60.amout = PC;
   v60.bamoffset = OpRead32(v60.modadd + 1);

   return 5;
}

static UINT32 am2PCDisplacementIndexed8(void)
{
   v60.amflag = 0;

   switch (v60.moddim)
   {
   case 0:
      v60.amout = PC + (INT8)OpRead8(v60.modadd + 2) + v60.reg[v60.modval & 0x1F];
      break;
   case 1:
      v60.amout = PC + (INT8)OpRead8(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 2;
      break;
   case 2:
      v60.amout = PC + (INT8)OpRead8(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 4;
      break;
   case 3:
      v60.amout = PC + (INT8)OpRead8(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 8;
      break;
   }

   return 3;
}

static UINT32 bam2PCDisplacementIndexed8(void)
{
   v60.amflag = 0;
   v60.amout = PC + (INT8)OpRead8(v60.modadd + 2);
   v60.bamoffset = v60.reg[v60.modval & 0x1F];

   return 3;
}

static UINT32 am2PCDisplacementIndexed16(void)
{
   v60.amflag = 0;

   switch (v60.moddim)
   {
   case 0:
      v60.amout = PC + (INT16)OpRead16(v60.modadd + 2) + v60.reg[v60.modval & 0x1F];
      break;
   case 1:
      v60.amout = PC + (INT16)OpRead16(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 2;
      break;
   case 2:
      v60.amout = PC + (INT16)OpRead16(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 4;
      break;
   case 3:
      v60.amout = PC + (INT16)OpRead16(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 8;
      break;
   }

   return 4;
}

static UINT32 bam2PCDisplacementIndexed16(void)
{
   v60.amflag = 0;
   v60.amout = PC + (INT16)OpRead16(v60.modadd + 2);
   v60.bamoffset = v60.reg[v60.modval & 0x1F];

   return 4;
}

static UINT32 am2PCDisplacementIndexed32(void)
{
   v60.amflag = 0;

   switch (v60.moddim)
   {
   case 0:
      v60.amout = PC + OpRead32(v60.modadd + 2) + v60.reg[v60.modval & 0x1F];
      break;
   case 1:
      v60.amout = PC + OpRead32(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 2;
      break;
   case 2:
      v60.amout = PC + OpRead32(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 4;
      break;
   case 3:
      v60.amout = PC + OpRead32(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 8;
      break;
   }

   return 6;
}

static UINT32 bam2PCDisplacementIndexed32(void)
{
   v60.amflag = 0;
   v60.amout = PC + OpRead32(v60.modadd + 2);
   v60.bamoffset = v60.reg[v60.modval & 0x1F];

   return 6;
}

static UINT32 am2DisplacementIndirect8(void)
{
   v60.amflag = 0;
   v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT8)OpRead8(v60.modadd + 1));

   return 2;
}

static UINT32 bam2DisplacementIndirect8(void)
{
   v60.amflag = 0;
   v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT8)OpRead8(v60.modadd + 1));
   v60.bamoffset = 0;
   return 2;
}

static UINT32 am2DisplacementIndirect16(void)
{
   v60.amflag = 0;
   v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT16)OpRead16(v60.modadd + 1));

   return 3;
}

static UINT32 bam2DisplacementIndirect16(void)
{
   v60.amflag = 0;
   v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT16)OpRead16(v60.modadd + 1));
   v60.bamoffset = 0;
   return 3;
}

static UINT32 am2DisplacementIndirect32(void)
{
   v60.amflag = 0;
   v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + OpRead32(v60.modadd + 1));

   return 5;
}

static UINT32 bam2DisplacementIndirect32(void)
{
   v60.amflag = 0;
   v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + OpRead32(v60.modadd + 1));
   v60.bamoffset = 0;

   return 5;
}

static UINT32 am2DisplacementIndirectIndexed8(void)
{
   v60.amflag = 0;

   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT8)OpRead8(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F];
      break;
   case 1:
      v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT8)OpRead8(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 2;
      break;
   case 2:
      v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT8)OpRead8(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 4;
      break;
   case 3:
      v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT8)OpRead8(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 8;
      break;
   }

   return 3;
}

static UINT32 bam2DisplacementIndirectIndexed8(void)
{
   v60.amflag = 0;
   v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT8)OpRead8(v60.modadd + 2));
   v60.bamoffset = v60.reg[v60.modval & 0x1F];

   return 3;
}

static UINT32 am2DisplacementIndirectIndexed16(void)
{
   v60.amflag = 0;

   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT16)OpRead16(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F];
      break;
   case 1:
      v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT16)OpRead16(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 2;
      break;
   case 2:
      v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT16)OpRead16(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 4;
      break;
   case 3:
      v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT16)OpRead16(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 8;
      break;
   }

   return 4;
}

static UINT32 bam2DisplacementIndirectIndexed16(void)
{
   v60.amflag = 0;
   v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT16)OpRead16(v60.modadd + 2));
   v60.bamoffset = v60.reg[v60.modval & 0x1F];

   return 4;
}

static UINT32 am2DisplacementIndirectIndexed32(void)
{
   v60.amflag = 0;

   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + OpRead32(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F];
      break;
   case 1:
      v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + OpRead32(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 2;
      break;
   case 2:
      v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + OpRead32(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 4;
      break;
   case 3:
      v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + OpRead32(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 8;
      break;
   }

   return 6;
}

static UINT32 bam2DisplacementIndirectIndexed32(void)
{
   v60.amflag = 0;
   v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + OpRead32(v60.modadd + 2));
   v60.bamoffset = v60.reg[v60.modval & 0x1F];

   return 6;
}

static UINT32 am2PCDisplacementIndirect8(void)
{
   v60.amflag = 0;
   v60.amout = read_dword_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 1));

   return 2;
}

static UINT32 bam2PCDisplacementIndirect8(void)
{
   v60.amflag = 0;
   v60.amout = read_dword_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 1));
   v60.bamoffset = 0;

   return 2;
}

static UINT32 am2PCDisplacementIndirect16(void)
{
   v60.amflag = 0;
   v60.amout = read_dword_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 1));

   return 3;
}

static UINT32 bam2PCDisplacementIndirect16(void)
{
   v60.amflag = 0;
   v60.amout = read_dword_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 1));
   v60.bamoffset = 0;

   return 3;
}

static UINT32 am2PCDisplacementIndirect32(void)
{
   v60.amflag = 0;
   v60.amout = read_dword_unaligned(&v60.program, PC + OpRead32(v60.modadd + 1));

   return 5;
}

static UINT32 bam2PCDisplacementIndirect32(void)
{
   v60.amflag = 0;
   v60.amout = read_dword_unaligned(&v60.program, PC + OpRead32(v60.modadd + 1));
   v60.bamoffset = 0;

   return 5;
}

static UINT32 am2PCDisplacementIndirectIndexed8(void)
{
   v60.amflag = 0;

   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_dword_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F];
      break;
   case 1:
      v60.amout = read_dword_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 2;
      break;
   case 2:
      v60.amout = read_dword_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 4;
      break;
   case 3:
      v60.amout = read_dword_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 8;
      break;
   }

   return 3;
}

static UINT32 bam2PCDisplacementIndirectIndexed8(void)
{
   v60.amflag = 0;
   v60.amout = read_dword_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 2));
   v60.bamoffset = v60.reg[v60.modval & 0x1F];

   return 3;
}

static UINT32 am2PCDisplacementIndirectIndexed16(void)
{
   v60.amflag = 0;

   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_dword_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F];
      break;
   case 1:
      v60.amout = read_dword_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 2;
      break;
   case 2:
      v60.amout = read_dword_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 4;
      break;
   case 3:
      v60.amout = read_dword_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 8;
      break;
   }

   return 4;
}

static UINT32 bam2PCDisplacementIndirectIndexed16(void)
{
   v60.amflag = 0;
   v60.amout = read_dword_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 2));
   v60.bamoffset = v60.reg[v60.modval & 0x1F];

   return 4;
}

static UINT32 am2PCDisplacementIndirectIndexed32(void)
{
   v60.amflag = 0;

   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_dword_unaligned(&v60.program, PC + OpRead32(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F];
      break;
   case 1:
      v60.amout = read_dword_unaligned(&v60.program, PC + OpRead32(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 2;
      break;
   case 2:
      v60.amout = read_dword_unaligned(&v60.program, PC + OpRead32(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 4;
      break;
   case 3:
      v60.amout = read_dword_unaligned(&v60.program, PC + OpRead32(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 8;
      break;
   }

   return 6;
}

static UINT32 bam2PCDisplacementIndirectIndexed32(void)
{
   v60.amflag = 0;
   v60.amout = read_dword_unaligned(&v60.program, PC + OpRead32(v60.modadd + 2));
   v60.bamoffset = v60.reg[v60.modval & 0x1F];

   return 6;
}

static UINT32 am2DoubleDisplacement8(void)
{
   v60.amflag = 0;
   v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT8)OpRead8(v60.modadd + 1)) + (INT8)OpRead8(v60.modadd + 2);

   return 3;
}

static UINT32 bam2DoubleDisplacement8(void)
{
   v60.amflag = 0;
   v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT8)OpRead8(v60.modadd + 1));
   v60.bamoffset = (INT8)OpRead8(v60.modadd + 2);

   return 3;
}

static UINT32 am2DoubleDisplacement16(void)
{
   v60.amflag = 0;
   v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT16)OpRead16(v60.modadd + 1)) + (INT16)OpRead16(v60.modadd + 3);

   return 5;
}

static UINT32 bam2DoubleDisplacement16(void)
{
   v60.amflag = 0;
   v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT16)OpRead16(v60.modadd + 1));
   v60.bamoffset = (INT8)OpRead8(v60.modadd + 3);

   return 5;
}

static UINT32 am2DoubleDisplacement32(void)
{
   v60.amflag = 0;
   v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + OpRead32(v60.modadd + 1)) + OpRead32(v60.modadd + 5);

   return 9;
}

static UINT32 bam2DoubleDisplacement32(void)
{
   v60.amflag = 0;
   v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + OpRead32(v60.modadd + 1));
   v60.bamoffset = OpRead32(v60.modadd + 5);

   return 9;
}

static UINT32 am2PCDoubleDisplacement8(void)
{
   v60.amflag = 0;
   v60.amout = read_dword_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 1)) + (INT8)OpRead8(v60.modadd + 2);

   return 3;
}

static UINT32 bam2PCDoubleDisplacement8(void)
{
   v60.amflag = 0;
   v60.amout = read_dword_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 1));
   v60.bamoffset = (INT8)OpRead8(v60.modadd + 2);

   return 3;
}

static UINT32 am2PCDoubleDisplacement16(void)
{
   v60.amflag = 0;
   v60.amout = read_dword_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 1)) + (INT16)OpRead16(v60.modadd + 3);

   return 5;
}

static UINT32 bam2PCDoubleDisplacement16(void)
{
   v60.amflag = 0;
   v60.amout = read_dword_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 1));
   v60.bamoffset = (INT8)OpRead8(v60.modadd + 3);

   return 5;
}

static UINT32 am2PCDoubleDisplacement32(void)
{
   v60.amflag = 0;
   v60.amout = read_dword_unaligned(&v60.program, PC + OpRead32(v60.modadd + 1)) + OpRead32(v60.modadd + 5);

   return 9;
}

static UINT32 bam2PCDoubleDisplacement32(void)
{
   v60.amflag = 0;
   v60.amout = read_dword_unaligned(&v60.program, PC + OpRead32(v60.modadd + 1));
   v60.bamoffset = OpRead32(v60.modadd + 5);

   return 9;
}

static UINT32 am2DirectAddress(void)
{
   v60.amflag = 0;
   v60.amout = OpRead32(v60.modadd + 1);

   return 5;
}

static UINT32 bam2DirectAddress(void)
{
   v60.amflag = 0;
   v60.amout = OpRead32(v60.modadd + 1);
   v60.bamoffset = 0;

   return 5;
}

static UINT32 am2DirectAddressIndexed(void)
{
   v60.amflag = 0;

   switch (v60.moddim)
   {
   case 0:
      v60.amout = OpRead32(v60.modadd + 2) + v60.reg[v60.modval & 0x1F];
      break;
   case 1:
      v60.amout = OpRead32(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 2;
      break;
   case 2:
      v60.amout = OpRead32(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 4;
      break;
   case 3:
      v60.amout = OpRead32(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 8;
      break;
   }

   return 6;
}

static UINT32 bam2DirectAddressIndexed(void)
{
   v60.amflag = 0;
   v60.amout = OpRead32(v60.modadd + 2);
   v60.bamoffset = v60.reg[v60.modval & 0x1F];

   return 6;
}

static UINT32 am2DirectAddressDeferred(void)
{
   v60.amflag = 0;
   v60.amout = read_dword_unaligned(&v60.program, OpRead32(v60.modadd + 1));

   return 5;
}

static UINT32 bam2DirectAddressDeferred(void)
{
   v60.amflag = 0;
   v60.amout = read_dword_unaligned(&v60.program, OpRead32(v60.modadd + 1));
   v60.bamoffset = 0;

   return 5;
}

static UINT32 am2DirectAddressDeferredIndexed(void)
{
   v60.amflag = 0;

   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_dword_unaligned(&v60.program, OpRead32(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F];
      break;
   case 1:
      v60.amout = read_dword_unaligned(&v60.program, OpRead32(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 2;
      break;
   case 2:
      v60.amout = read_dword_unaligned(&v60.program, OpRead32(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 4;
      break;
   case 3:
      v60.amout = read_dword_unaligned(&v60.program, OpRead32(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 8;
      break;
   }

   return 6;
}

static UINT32 bam2DirectAddressDeferredIndexed(void)
{
   v60.amflag = 0;
   v60.amout = read_dword_unaligned(&v60.program, OpRead32(v60.modadd + 2));
   v60.bamoffset = v60.reg[v60.modval & 0x1F];

   return 6;
}

static UINT32 am2Immediate(void)
{
   v60.amflag = 0;
   return am1Immediate();
}

static UINT32 am2ImmediateQuick(void)
{
   v60.amflag = 0;
   return am1ImmediateQuick();
}

/* AM2 Tables (for ReadAMAddress) */

static UINT32 am2Error1(void)
{
   /* F1 Super Lap comes here. It gets what the operand before had, which has to stay one of the
    * registers if it is one. */
   if (v60.amflag)
      v60.amout &= 0x1F;
   return 0;
}

static UINT32 am2Error2(void)
{
   fatalerror("CPU - AM2 - 2 (PC=%06x)\n", PC);
   return 0;
}

static UINT32 am2Error4(void)
{
   fatalerror("CPU - AM2 - 4 (PC=%06x)\n", PC);
   return 0;
}

static UINT32 am2Error5(void)
{
   fatalerror("CPU - AM2 - 5 (PC=%06x)\n", PC);
   return 0;
}

static UINT32 bam2Error1(void)
{
   fatalerror("CPU - BAM2 - 1 (PC=%06x)\n", PC);
   return 0;
}

static UINT32 bam2Error2(void)
{
   fatalerror("CPU - BAM2 - 2 (PC=%06x)\n", PC);
   return 0;
}

static UINT32 bam2Error4(void)
{
   fatalerror("CPU - BAM2 - 4 (PC=%06x)\n", PC);
   return 0;
}

static UINT32 bam2Error5(void)
{
   fatalerror("CPU - BAM2 - 5 (PC=%06x)\n", PC);
   return 0;
}

static UINT32 bam2Error6(void)
{
   fatalerror("CPU - BAM2 - 6 (PC=%06x)\n", PC);
   return 0;
}

static const am_func AMTable2_G7a[16] =
{
   am2PCDisplacementIndexed8,
   am2PCDisplacementIndexed16,
   am2PCDisplacementIndexed32,
   am2DirectAddressIndexed,
   am2Error5,
   am2Error5,
   am2Error5,
   am2Error5,
   am2PCDisplacementIndirectIndexed8,
   am2PCDisplacementIndirectIndexed16,
   am2PCDisplacementIndirectIndexed32,
   am2DirectAddressDeferredIndexed,
   am2Error5,
   am2Error5,
   am2Error5,
   am2Error5
};

static const am_func BAMTable2_G7a[16] =
{
   bam2PCDisplacementIndexed8,
   bam2PCDisplacementIndexed16,
   bam2PCDisplacementIndexed32,
   bam2DirectAddressIndexed,
   bam2Error5,
   bam2Error5,
   bam2Error5,
   bam2Error5,
   bam2PCDisplacementIndirectIndexed8,
   bam2PCDisplacementIndirectIndexed16,
   bam2PCDisplacementIndirectIndexed32,
   bam2DirectAddressDeferredIndexed,
   bam2Error5,
   bam2Error5,
   bam2Error5,
   bam2Error5
};

static UINT32 am2Group7a(void)
{
   if (!(v60.modval2 & 0x10))
      return am2Error4();

   return AMTable2_G7a[v60.modval2 & 0xF]();
}

static UINT32 bam2Group7a(void)
{
   if (!(v60.modval2 & 0x10))
      return bam2Error4();

   return BAMTable2_G7a[v60.modval2 & 0xF]();
}

static const am_func AMTable2_G7[32] =
{
   am2ImmediateQuick,
   am2ImmediateQuick,
   am2ImmediateQuick,
   am2ImmediateQuick,
   am2ImmediateQuick,
   am2ImmediateQuick,
   am2ImmediateQuick,
   am2ImmediateQuick,
   am2ImmediateQuick,
   am2ImmediateQuick,
   am2ImmediateQuick,
   am2ImmediateQuick,
   am2ImmediateQuick,
   am2ImmediateQuick,
   am2ImmediateQuick,
   am2ImmediateQuick,
   am2PCDisplacement8,
   am2PCDisplacement16,
   am2PCDisplacement32,
   am2DirectAddress,
   am2Immediate,
   am2Error2,
   am2Error2,
   am2Error2,
   am2PCDisplacementIndirect8,
   am2PCDisplacementIndirect16,
   am2PCDisplacementIndirect32,
   am2DirectAddressDeferred,
   am2PCDoubleDisplacement8,
   am2PCDoubleDisplacement16,
   am2PCDoubleDisplacement32,
   am2Error2
};

static const am_func BAMTable2_G7[32] =
{
   bam2Error6,
   bam2Error6,
   bam2Error6,
   bam2Error6,
   bam2Error6,
   bam2Error6,
   bam2Error6,
   bam2Error6,
   bam2Error6,
   bam2Error6,
   bam2Error6,
   bam2Error6,
   bam2Error6,
   bam2Error6,
   bam2Error6,
   bam2Error6,
   bam2PCDisplacement8,
   bam2PCDisplacement16,
   bam2PCDisplacement32,
   bam2DirectAddress,
   bam2Error6,
   bam2Error2,
   bam2Error2,
   bam2Error2,
   bam2PCDisplacementIndirect8,
   bam2PCDisplacementIndirect16,
   bam2PCDisplacementIndirect32,
   bam2DirectAddressDeferred,
   bam2PCDoubleDisplacement8,
   bam2PCDoubleDisplacement16,
   bam2PCDoubleDisplacement32,
   bam2Error2
};

static const am_func AMTable2_G6[8] =
{
   am2DisplacementIndexed8,
   am2DisplacementIndexed16,
   am2DisplacementIndexed32,
   am2RegisterIndirectIndexed,
   am2DisplacementIndirectIndexed8,
   am2DisplacementIndirectIndexed16,
   am2DisplacementIndirectIndexed32,
   am2Group7a
};

static const am_func BAMTable2_G6[8] =
{
   bam2DisplacementIndexed8,
   bam2DisplacementIndexed16,
   bam2DisplacementIndexed32,
   bam2RegisterIndirectIndexed,
   bam2DisplacementIndirectIndexed8,
   bam2DisplacementIndirectIndexed16,
   bam2DisplacementIndirectIndexed32,
   bam2Group7a
};

static UINT32 am2Group6(void)
{
   v60.modval2 = OpRead8(v60.modadd + 1);
   return AMTable2_G6[v60.modval2 >> 5]();
}
static UINT32 bam2Group6(void)
{
   v60.modval2 = OpRead8(v60.modadd + 1);
   return BAMTable2_G6[v60.modval2 >> 5]();
}

static UINT32 am2Group7(void)
{
   return AMTable2_G7[v60.modval & 0x1F]();
}
static UINT32 bam2Group7(void)
{
   return BAMTable2_G7[v60.modval & 0x1F]();
}

static const am_func AMTable2[2][8] =
{
   {
      am2Displacement8,
      am2Displacement16,
      am2Displacement32,
      am2RegisterIndirect,
      am2DisplacementIndirect8,
      am2DisplacementIndirect16,
      am2DisplacementIndirect32,
      am2Group7
   },

   {
      am2DoubleDisplacement8,
      am2DoubleDisplacement16,
      am2DoubleDisplacement32,
      am2Register,
      am2Autoincrement,
      am2Autodecrement,
      am2Group6,
      am2Error1
   }
};

static const am_func BAMTable2[2][8] =
{
   {
      bam2Displacement8,
      bam2Displacement16,
      bam2Displacement32,
      bam2RegisterIndirect,
      bam2DisplacementIndirect8,
      bam2DisplacementIndirect16,
      bam2DisplacementIndirect32,
      bam2Group7
   },

   {
      bam2DoubleDisplacement8,
      bam2DoubleDisplacement16,
      bam2DoubleDisplacement32,
      bam2Error6,
      bam2Autoincrement,
      bam2Autodecrement,
      bam2Group6,
      bam2Error1
   }
};
