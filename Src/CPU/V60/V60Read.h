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
 * V60Read.h
 *
 * Based on original work by Farfetch'd and R. Belmont in MAME. Portions
 * Copyright (c) Farfetch'd and R. Belmont, used under the BSD 3-Clause
 * License: see Docs/README.txt.
 *
 * From Supermodel, ported to it from MAME (src/devices/cpu/v60/am1.hxx).
 */

/* AM1 Functions (for ReadAM) */

static UINT32 am1Register(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = (UINT8)v60.reg[v60.modval & 0x1F];
      break;
   case 1:
      v60.amout = (UINT16)v60.reg[v60.modval & 0x1F];
      break;
   case 2:
      v60.amout = v60.reg[v60.modval & 0x1F];
      break;
   }

   return 1;
}

static UINT32 am1RegisterIndirect(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, v60.reg[v60.modval & 0x1F]);
      break;
   case 1:
      v60.amout = read_word_unaligned(&v60.program, v60.reg[v60.modval & 0x1F]);
      break;
   case 2:
      v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F]);
      break;
   }

   return 1;
}

static UINT32 bam1RegisterIndirect(void)
{
   v60.bamoffset = 0;
   v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F]);
   return 1;
}

static UINT32 am1RegisterIndirectIndexed(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, v60.reg[v60.modval2 & 0x1F] + v60.reg[v60.modval & 0x1F]);
      break;
   case 1:
      v60.amout = read_word_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + v60.reg[v60.modval & 0x1F] * 2);
      break;
   case 2:
      v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + v60.reg[v60.modval & 0x1F] * 4);
      break;
   }

   return 2;
}

static UINT32 bam1RegisterIndirectIndexed(void)
{
   v60.bamoffset = v60.reg[v60.modval & 0x1F];
   v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + v60.bamoffset / 8);
   v60.bamoffset&=7;
   return 2;
}

static UINT32 am1Autoincrement(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, v60.reg[v60.modval & 0x1F]);
      v60.reg[v60.modval & 0x1F]++;
      break;
   case 1:
      v60.amout = read_word_unaligned(&v60.program, v60.reg[v60.modval & 0x1F]);
      v60.reg[v60.modval & 0x1F] +=2;
      break;
   case 2:
      v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F]);
      v60.reg[v60.modval & 0x1F] +=4;
      break;
   }

   return 1;
}

static UINT32 bam1Autoincrement(void)
{
   v60.bamoffset = 0;
   v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F]);
   switch (v60.moddim)
   {
   case 10:
      v60.reg[v60.modval & 0x1F] +=1;
      break;
   case 11:
      v60.reg[v60.modval & 0x1F] +=4;
      break;
   default:
      fatalerror("CPU - BAM1 - 7\n", 0);
      return 0;
      break;
   }
   return 1;
}

static UINT32 am1Autodecrement(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.reg[v60.modval & 0x1F]--;
      v60.amout = read_byte(&v60.program, v60.reg[v60.modval & 0x1F]);
      break;
   case 1:
      v60.reg[v60.modval & 0x1F]-=2;
      v60.amout = read_word_unaligned(&v60.program, v60.reg[v60.modval & 0x1F]);
      break;
   case 2:
      v60.reg[v60.modval & 0x1F]-=4;
      v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F]);
      break;
   }

   return 1;
}

static UINT32 bam1Autodecrement(void)
{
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
      fatalerror("CPU - BAM1 - 7\n", 0);
      return 0;
      break;
   }
   v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F]);
   return 1;
}

static UINT32 am1Displacement8(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, v60.reg[v60.modval & 0x1F] + (INT8)OpRead8(v60.modadd + 1));
      break;
   case 1:
      v60.amout = read_word_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT8)OpRead8(v60.modadd + 1));
      break;
   case 2:
      v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT8)OpRead8(v60.modadd + 1));
      break;
   }

   return 2;
}

static UINT32 bam1Displacement8(void)
{
   v60.bamoffset = read_byte(&v60.program, v60.modadd + 1);
   v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + v60.bamoffset / 8);
   v60.bamoffset&=7;
   return 2;
}

static UINT32 am1Displacement16(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, v60.reg[v60.modval & 0x1F] + (INT16)OpRead16(v60.modadd + 1));
      break;
   case 1:
      v60.amout = read_word_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT16)OpRead16(v60.modadd + 1));
      break;
   case 2:
      v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT16)OpRead16(v60.modadd + 1));
      break;
   }

   return 3;
}

static UINT32 bam1Displacement16(void)
{
   v60.bamoffset = OpRead16(v60.modadd + 1);
   v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + v60.bamoffset / 8);
   v60.bamoffset&=7;
   return 3;
}

static UINT32 am1Displacement32(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, v60.reg[v60.modval & 0x1F] + OpRead32(v60.modadd + 1));
      break;
   case 1:
      v60.amout = read_word_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + OpRead32(v60.modadd + 1));
      break;
   case 2:
      v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + OpRead32(v60.modadd + 1));
      break;
   }

   return 5;
}

static UINT32 bam1Displacement32(void)
{
   v60.bamoffset = OpRead32(v60.modadd + 1);
   v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + v60.bamoffset / 8);
   v60.bamoffset&=7;
   return 5;
}

static UINT32 am1DisplacementIndexed8(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT8)OpRead8(v60.modadd + 2) + v60.reg[v60.modval & 0x1F]);
      break;
   case 1:
      v60.amout = read_word_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT8)OpRead8(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 2);
      break;
   case 2:
      v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT8)OpRead8(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 4);
      break;
   }

   return 3;
}

static UINT32 bam1DisplacementIndexed8(void)
{
   v60.bamoffset = v60.reg[v60.modval & 0x1F];
   v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT8)OpRead8(v60.modadd + 2) + v60.bamoffset / 8);
   v60.bamoffset&=7;
   return 3;
}

static UINT32 am1DisplacementIndexed16(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT16)OpRead16(v60.modadd + 2) + v60.reg[v60.modval & 0x1F]);
      break;
   case 1:
      v60.amout = read_word_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT16)OpRead16(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 2);
      break;
   case 2:
      v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT16)OpRead16(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 4);
      break;
   }

   return 4;
}

static UINT32 bam1DisplacementIndexed16(void)
{
   v60.bamoffset = v60.reg[v60.modval & 0x1F];
   v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT16)OpRead16(v60.modadd + 2) + v60.bamoffset / 8);
   v60.bamoffset&=7;
   return 4;
}

static UINT32 am1DisplacementIndexed32(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, v60.reg[v60.modval2 & 0x1F] + OpRead32(v60.modadd + 2) + v60.reg[v60.modval & 0x1F]);
      break;
   case 1:
      v60.amout = read_word_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + OpRead32(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 2);
      break;
   case 2:
      v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + OpRead32(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 4);
      break;
   }

   return 6;
}

static UINT32 bam1DisplacementIndexed32(void)
{
   v60.bamoffset = v60.reg[v60.modval & 0x1F];
   v60.amout = read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + OpRead32(v60.modadd + 2) + v60.bamoffset / 8);
   v60.bamoffset&=7;
   return 6;
}

static UINT32 am1PCDisplacement8(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, PC + (INT8)OpRead8(v60.modadd + 1));
      break;
   case 1:
      v60.amout = read_word_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 1));
      break;
   case 2:
      v60.amout = read_dword_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 1));
      break;
   }

   return 2;
}

static UINT32 bam1PCDisplacement8(void)
{
   v60.bamoffset = OpRead8(v60.modadd + 1);
   v60.amout = read_dword_unaligned(&v60.program, PC + v60.bamoffset / 8);
   v60.bamoffset&=7;
   return 2;
}

static UINT32 am1PCDisplacement16(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, PC + (INT16)OpRead16(v60.modadd + 1));
      break;
   case 1:
      v60.amout = read_word_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 1));
      break;
   case 2:
      v60.amout = read_dword_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 1));
      break;
   }

   return 3;
}

static UINT32 bam1PCDisplacement16(void)
{
   v60.bamoffset = OpRead16(v60.modadd + 1);
   v60.amout = read_dword_unaligned(&v60.program, PC + v60.bamoffset / 8);
   v60.bamoffset&=7;
   return 3;
}

static UINT32 am1PCDisplacement32(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, PC + OpRead32(v60.modadd + 1));
      break;
   case 1:
      v60.amout = read_word_unaligned(&v60.program, PC + OpRead32(v60.modadd + 1));
      break;
   case 2:
      v60.amout = read_dword_unaligned(&v60.program, PC + OpRead32(v60.modadd + 1));
      break;
   }

   return 5;
}

static UINT32 bam1PCDisplacement32(void)
{
   v60.bamoffset = OpRead32(v60.modadd + 1);
   v60.amout = read_dword_unaligned(&v60.program, PC + v60.bamoffset / 8);
   v60.bamoffset&=7;
   return 5;
}

static UINT32 am1PCDisplacementIndexed8(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, PC + (INT8)OpRead8(v60.modadd + 2) + v60.reg[v60.modval & 0x1F]);
      break;
   case 1:
      v60.amout = read_word_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 2);
      break;
   case 2:
      v60.amout = read_dword_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 4);
      break;
   }

   return 3;
}

static UINT32 bam1PCDisplacementIndexed8(void)
{
   v60.bamoffset = v60.reg[v60.modval & 0x1F];
   v60.amout = read_dword_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 2) + v60.bamoffset / 8);
   v60.bamoffset&=7;
   return 3;
}

static UINT32 am1PCDisplacementIndexed16(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, PC + (INT16)OpRead16(v60.modadd + 2) + v60.reg[v60.modval & 0x1F]);
      break;
   case 1:
      v60.amout = read_word_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 2);
      break;
   case 2:
      v60.amout = read_dword_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 4);
      break;
   }

   return 4;
}

static UINT32 bam1PCDisplacementIndexed16(void)
{
   v60.bamoffset = v60.reg[v60.modval & 0x1F];
   v60.amout = read_dword_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 2) + v60.bamoffset / 8);
   v60.bamoffset&=7;
   return 4;
}

static UINT32 am1PCDisplacementIndexed32(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, PC + OpRead32(v60.modadd + 2) + v60.reg[v60.modval & 0x1F]);
      break;
   case 1:
      v60.amout = read_word_unaligned(&v60.program, PC + OpRead32(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 2);
      break;
   case 2:
      v60.amout = read_dword_unaligned(&v60.program, PC + OpRead32(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 4);
      break;
   }

   return 6;
}

static UINT32 bam1PCDisplacementIndexed32(void)
{
   v60.bamoffset = v60.reg[v60.modval & 0x1F];
   v60.amout = read_dword_unaligned(&v60.program, PC + OpRead32(v60.modadd + 2) + v60.bamoffset / 8);
   v60.bamoffset&=7;
   return 6;
}

static UINT32 am1DisplacementIndirect8(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT8)OpRead8(v60.modadd + 1)));
      break;
   case 1:
      v60.amout = read_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT8)OpRead8(v60.modadd + 1)));
      break;
   case 2:
      v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT8)OpRead8(v60.modadd + 1)));
      break;
   }

   return 2;
}

static UINT32 bam1DisplacementIndirect8(void)
{
   v60.bamoffset = 0;
   v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT8)OpRead8(v60.modadd + 1)));
   return 2;
}

static UINT32 am1DisplacementIndirect16(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT16)OpRead16(v60.modadd + 1)));
      break;
   case 1:
      v60.amout = read_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT16)OpRead16(v60.modadd + 1)));
      break;
   case 2:
      v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT16)OpRead16(v60.modadd + 1)));
      break;
   }

   return 3;
}

static UINT32 bam1DisplacementIndirect16(void)
{
   v60.bamoffset = 0;
   v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT16)OpRead16(v60.modadd + 1)));
   return 3;
}

static UINT32 am1DisplacementIndirect32(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + OpRead32(v60.modadd + 1)));
      break;
   case 1:
      v60.amout = read_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + OpRead32(v60.modadd + 1)));
      break;
   case 2:
      v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + OpRead32(v60.modadd + 1)));
      break;
   }

   return 5;
}

static UINT32 bam1DisplacementIndirect32(void)
{
   v60.bamoffset = 0;
   v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + OpRead32(v60.modadd + 1)));
   return 5;
}

static UINT32 am1DisplacementIndirectIndexed8(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT8)OpRead8(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F]);
      break;
   case 1:
      v60.amout = read_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT8)OpRead8(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 2);
      break;
   case 2:
      v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT8)OpRead8(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 4);
      break;
   }

   return 3;
}

static UINT32 bam1DisplacementIndirectIndexed8(void)
{
   v60.bamoffset = v60.reg[v60.modval & 0x1F];
   v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT8)OpRead8(v60.modadd + 2)) + v60.bamoffset / 8);
   v60.bamoffset&=7;
   return 3;
}

static UINT32 am1DisplacementIndirectIndexed16(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT16)OpRead16(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F]);
      break;
   case 1:
      v60.amout = read_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT16)OpRead16(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 2);
      break;
   case 2:
      v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT16)OpRead16(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 4);
      break;
   }

   return 4;
}

static UINT32 bam1DisplacementIndirectIndexed16(void)
{
   v60.bamoffset = v60.reg[v60.modval & 0x1F];
   v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT16)OpRead16(v60.modadd + 2)) + v60.bamoffset / 8);
   v60.bamoffset&=7;
   return 4;
}

static UINT32 am1DisplacementIndirectIndexed32(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + OpRead32(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F]);
      break;
   case 1:
      v60.amout = read_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + OpRead32(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 2);
      break;
   case 2:
      v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + OpRead32(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 4);
      break;
   }

   return 6;
}

static UINT32 bam1DisplacementIndirectIndexed32(void)
{
   v60.bamoffset = v60.reg[v60.modval & 0x1F];
   v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + OpRead32(v60.modadd + 2)) + v60.bamoffset / 8);
   v60.bamoffset&=7;
   return 6;
}

static UINT32 am1PCDisplacementIndirect8(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, read_dword_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 1)));
      break;
   case 1:
      v60.amout = read_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 1)));
      break;
   case 2:
      v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 1)));
      break;
   }

   return 2;
}

static UINT32 bam1PCDisplacementIndirect8(void)
{
   v60.bamoffset = 0;
   v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 1)));
   return 2;
}

static UINT32 am1PCDisplacementIndirect16(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, read_dword_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 1)));
      break;
   case 1:
      v60.amout = read_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 1)));
      break;
   case 2:
      v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 1)));
      break;
   }

   return 3;
}

static UINT32 bam1PCDisplacementIndirect16(void)
{
   v60.bamoffset = 0;
   v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 1)));
   return 3;
}

static UINT32 am1PCDisplacementIndirect32(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, read_dword_unaligned(&v60.program, PC + OpRead32(v60.modadd + 1)));
      break;
   case 1:
      v60.amout = read_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + OpRead32(v60.modadd + 1)));
      break;
   case 2:
      v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + OpRead32(v60.modadd + 1)));
      break;
   }

   return 5;
}

static UINT32 bam1PCDisplacementIndirect32(void)
{
   v60.bamoffset = 0;
   v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + OpRead32(v60.modadd + 1)));
   return 5;
}

static UINT32 am1PCDisplacementIndirectIndexed8(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, read_dword_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F]);
      break;
   case 1:
      v60.amout = read_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 2);
      break;
   case 2:
      v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 4);
      break;
   }

   return 3;
}

static UINT32 bam1PCDisplacementIndirectIndexed8(void)
{
   v60.bamoffset = v60.reg[v60.modval & 0x1F];
   v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 2)) + v60.bamoffset / 8);
   v60.bamoffset&=7;
   return 3;
}

static UINT32 am1PCDisplacementIndirectIndexed16(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, read_dword_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F]);
      break;
   case 1:
      v60.amout = read_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 2);
      break;
   case 2:
      v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 4);
      break;
   }

   return 4;
}

static UINT32 bam1PCDisplacementIndirectIndexed16(void)
{
   v60.bamoffset = v60.reg[v60.modval & 0x1F];
   v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 2)) + v60.bamoffset / 8);
   v60.bamoffset&=7;
   return 4;
}

static UINT32 am1PCDisplacementIndirectIndexed32(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, read_dword_unaligned(&v60.program, PC + OpRead32(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F]);
      break;
   case 1:
      v60.amout = read_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + OpRead32(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 2);
      break;
   case 2:
      v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + OpRead32(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 4);
      break;
   }

   return 6;
}

static UINT32 bam1PCDisplacementIndirectIndexed32(void)
{
   v60.bamoffset = v60.reg[v60.modval & 0x1F];
   v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + OpRead32(v60.modadd + 2)) + v60.bamoffset / 8);
   v60.bamoffset&=7;
   return 6;
}

static UINT32 am1DoubleDisplacement8(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT8)OpRead8(v60.modadd + 1)) + (INT8)OpRead8(v60.modadd + 2));
      break;

   case 1:
      v60.amout = read_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT8)OpRead8(v60.modadd + 1)) + (INT8)OpRead8(v60.modadd + 2));
      break;

   case 2:
      v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT8)OpRead8(v60.modadd + 1)) + (INT8)OpRead8(v60.modadd + 2));
      break;
   }

   return 3;
}

static UINT32 bam1DoubleDisplacement8(void)
{
   v60.bamoffset = OpRead8(v60.modadd + 2);
   v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT8)OpRead8(v60.modadd + 1)) + v60.bamoffset / 8);
   v60.bamoffset&=7;
   return 3;
}

static UINT32 am1DoubleDisplacement16(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT16)OpRead16(v60.modadd + 1)) + (INT16)OpRead16(v60.modadd + 3));
      break;

   case 1:
      v60.amout = read_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT16)OpRead16(v60.modadd + 1)) + (INT16)OpRead16(v60.modadd + 3));
      break;

   case 2:
      v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT16)OpRead16(v60.modadd + 1)) + (INT16)OpRead16(v60.modadd + 3));
      break;
   }

   return 5;
}

static UINT32 bam1DoubleDisplacement16(void)
{
   v60.bamoffset = OpRead16(v60.modadd + 3);
   v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT16)OpRead16(v60.modadd + 1)) + v60.bamoffset / 8);
   v60.bamoffset&=7;
   return 5;
}

static UINT32 am1DoubleDisplacement32(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + OpRead32(v60.modadd + 1)) + OpRead32(v60.modadd + 5));
      break;

   case 1:
      v60.amout = read_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + OpRead32(v60.modadd + 1)) + OpRead32(v60.modadd + 5));
      break;

   case 2:
      v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + OpRead32(v60.modadd + 1)) + OpRead32(v60.modadd + 5));
      break;
   }

   return 9;
}

static UINT32 bam1DoubleDisplacement32(void)
{
   v60.bamoffset = OpRead32(v60.modadd + 5);
   v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + OpRead32(v60.modadd + 1)) + v60.bamoffset / 8);
   v60.bamoffset&=7;
   return 9;
}

static UINT32 am1PCDoubleDisplacement8(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, read_dword_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 1)) + (INT8)OpRead8(v60.modadd + 2));
      break;

   case 1:
      v60.amout = read_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 1)) + (INT8)OpRead8(v60.modadd + 2));
      break;

   case 2:
      v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 1)) + (INT8)OpRead8(v60.modadd + 2));
      break;
   }

   return 3;
}

static UINT32 bam1PCDoubleDisplacement8(void)
{
   v60.bamoffset = OpRead8(v60.modadd + 2);
   v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 1)) + v60.bamoffset / 8);
   v60.bamoffset&=7;
   return 3;
}

static UINT32 am1PCDoubleDisplacement16(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, read_dword_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 1)) + (INT16)OpRead16(v60.modadd + 3));
      break;

   case 1:
      v60.amout = read_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 1)) + (INT16)OpRead16(v60.modadd + 3));
      break;

   case 2:
      v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 1)) + (INT16)OpRead16(v60.modadd + 3));
      break;
   }

   return 5;
}

static UINT32 bam1PCDoubleDisplacement16(void)
{
   v60.bamoffset = OpRead16(v60.modadd + 3);
   v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 1)) + v60.bamoffset / 8);
   v60.bamoffset&=7;
   return 5;
}

static UINT32 am1PCDoubleDisplacement32(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, read_dword_unaligned(&v60.program, PC + OpRead32(v60.modadd + 1)) + OpRead32(v60.modadd + 5));
      break;

   case 1:
      v60.amout = read_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + OpRead32(v60.modadd + 1)) + OpRead32(v60.modadd + 5));
      break;

   case 2:
      v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + OpRead32(v60.modadd + 1)) + OpRead32(v60.modadd + 5));
      break;
   }

   return 9;
}

static UINT32 bam1PCDoubleDisplacement32(void)
{
   v60.bamoffset = OpRead32(v60.modadd + 5);
   v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + OpRead32(v60.modadd + 1)) + v60.bamoffset / 8);
   v60.bamoffset&=7;
   return 9;
}

static UINT32 am1DirectAddress(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, OpRead32(v60.modadd + 1));
      break;

   case 1:
      v60.amout = read_word_unaligned(&v60.program, OpRead32(v60.modadd + 1));
      break;

   case 2:
      v60.amout = read_dword_unaligned(&v60.program, OpRead32(v60.modadd + 1));
      break;
   }

   return 5;
}

static UINT32 bam1DirectAddress(void)
{
   v60.bamoffset = 0;
   v60.amout = read_dword_unaligned(&v60.program, OpRead32(v60.modadd + 1));
   return 5;
}

static UINT32 am1DirectAddressIndexed(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, OpRead32(v60.modadd + 2) + v60.reg[v60.modval & 0x1F]);
      break;

   case 1:
      v60.amout = read_word_unaligned(&v60.program, OpRead32(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 2);
      break;

   case 2:
      v60.amout = read_dword_unaligned(&v60.program, OpRead32(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 4);
      break;
   }

   return 6;
}

static UINT32 bam1DirectAddressIndexed(void)
{
   v60.bamoffset = v60.reg[v60.modval & 0x1F];
   v60.amout = read_dword_unaligned(&v60.program, OpRead32(v60.modadd + 2) + v60.bamoffset / 8);
   v60.bamoffset&=7;
   return 6;
}

static UINT32 am1DirectAddressDeferred(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, read_dword_unaligned(&v60.program, OpRead32(v60.modadd + 1)));
      break;

   case 1:
      v60.amout = read_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, OpRead32(v60.modadd + 1)));
      break;

   case 2:
      v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, OpRead32(v60.modadd + 1)));
      break;
   }

   return 5;
}

static UINT32 bam1DirectAddressDeferred(void)
{
   v60.bamoffset = 0;
   v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, OpRead32(v60.modadd + 1)));
   return 5;
}

static UINT32 am1DirectAddressDeferredIndexed(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = read_byte(&v60.program, read_dword_unaligned(&v60.program, OpRead32(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F]);
      break;

   case 1:
      v60.amout = read_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, OpRead32(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 2);
      break;

   case 2:
      v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, OpRead32(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 4);
      break;
   }

   return 6;
}

static UINT32 bam1DirectAddressDeferredIndexed(void)
{
   v60.bamoffset = v60.reg[v60.modval & 0x1F];
   v60.amout = read_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, OpRead32(v60.modadd + 2)) + v60.bamoffset / 8);
   v60.bamoffset&=7;
   return 6;
}

static UINT32 am1Immediate(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.amout = OpRead8(v60.modadd + 1);
      return 2;

   case 1:
      v60.amout = OpRead16(v60.modadd + 1);
      return 3;

   case 2:
      v60.amout = OpRead32(v60.modadd + 1);
      return 5;
   }

   return 1;
}

static UINT32 am1ImmediateQuick(void)
{
   v60.amout = v60.modval & 0xF;
   return 1;
}

/* AM1 Tables (for ReadAM) */

static UINT32 am1Error1(void)
{
   fatalerror("CPU - AM1 - 1 (PC=%06x)\n", PC);
   return 0;
}

static UINT32 bam1Error1(void)
{
   fatalerror("CPU - BAM1 - 1 (PC=%06x)\n", PC);
   return 0;
}

static UINT32 am1Error2(void)
{
   fatalerror("CPU - AM1 - 2 (PC=%06x)\n", PC);
   return 0;
}

static UINT32 bam1Error2(void)
{
   fatalerror("CPU - BAM1 - 2 (PC=%06x)\n", PC);
   return 0;
}

static UINT32 am1Error4(void)
{
   fatalerror("CPU - AM1 - 4 (PC=%06x)\n", PC);
   return 0;
}

static UINT32 bam1Error4(void)
{
   fatalerror("CPU - BAM1 - 4 (PC=%06x)\n", PC);
   return 0;
}

static UINT32 am1Error5(void)
{
   fatalerror("CPU - AM1 - 5 (PC=%06x)\n", PC);
   return 0;
}

static UINT32 bam1Error5(void)
{
   fatalerror("CPU - BAM1 - 5 (PC=%06x)\n", PC);
   return 0;
}

static UINT32 bam1Error6(void)
{
   fatalerror("CPU - BAM1 - 6 (PC=%06x)\n", PC);
   return 0;
}

static const am_func AMTable1_G7a[16] =
{
   am1PCDisplacementIndexed8,
   am1PCDisplacementIndexed16,
   am1PCDisplacementIndexed32,
   am1DirectAddressIndexed,
   am1Error5,
   am1Error5,
   am1Error5,
   am1Error5,
   am1PCDisplacementIndirectIndexed8,
   am1PCDisplacementIndirectIndexed16,
   am1PCDisplacementIndirectIndexed32,
   am1DirectAddressDeferredIndexed,
   am1Error5,
   am1Error5,
   am1Error5,
   am1Error5
};

static const am_func BAMTable1_G7a[16] =
{
   bam1PCDisplacementIndexed8,
   bam1PCDisplacementIndexed16,
   bam1PCDisplacementIndexed32,
   bam1DirectAddressIndexed,
   bam1Error5,
   bam1Error5,
   bam1Error5,
   bam1Error5,
   bam1PCDisplacementIndirectIndexed8,
   bam1PCDisplacementIndirectIndexed16,
   bam1PCDisplacementIndirectIndexed32,
   bam1DirectAddressDeferredIndexed,
   bam1Error5,
   bam1Error5,
   bam1Error5,
   bam1Error5
};

static UINT32 am1Group7a(void)
{
   if (!(v60.modval2 & 0x10))
      return am1Error4();

   return AMTable1_G7a[v60.modval2 & 0xF]();
}

static UINT32 bam1Group7a(void)
{
   if (!(v60.modval2 & 0x10))
      return bam1Error4();

   return BAMTable1_G7a[v60.modval2 & 0xF]();
}

static const am_func AMTable1_G7[32] =
{
   am1ImmediateQuick,
   am1ImmediateQuick,
   am1ImmediateQuick,
   am1ImmediateQuick,
   am1ImmediateQuick,
   am1ImmediateQuick,
   am1ImmediateQuick,
   am1ImmediateQuick,
   am1ImmediateQuick,
   am1ImmediateQuick,
   am1ImmediateQuick,
   am1ImmediateQuick,
   am1ImmediateQuick,
   am1ImmediateQuick,
   am1ImmediateQuick,
   am1ImmediateQuick,
   am1PCDisplacement8,
   am1PCDisplacement16,
   am1PCDisplacement32,
   am1DirectAddress,
   am1Immediate,
   am1Error2,
   am1Error2,
   am1Error2,
   am1PCDisplacementIndirect8,
   am1PCDisplacementIndirect16,
   am1PCDisplacementIndirect32,
   am1DirectAddressDeferred,
   am1PCDoubleDisplacement8,
   am1PCDoubleDisplacement16,
   am1PCDoubleDisplacement32,
   am1Error2
};

static const am_func BAMTable1_G7[32] =
{
   bam1Error6,
   bam1Error6,
   bam1Error6,
   bam1Error6,
   bam1Error6,
   bam1Error6,
   bam1Error6,
   bam1Error6,
   bam1Error6,
   bam1Error6,
   bam1Error6,
   bam1Error6,
   bam1Error6,
   bam1Error6,
   bam1Error6,
   bam1Error6,
   bam1PCDisplacement8,
   bam1PCDisplacement16,
   bam1PCDisplacement32,
   bam1DirectAddress,
   bam1Error6,
   bam1Error2,
   bam1Error2,
   bam1Error2,
   bam1PCDisplacementIndirect8,
   bam1PCDisplacementIndirect16,
   bam1PCDisplacementIndirect32,
   bam1DirectAddressDeferred,
   bam1PCDoubleDisplacement8,
   bam1PCDoubleDisplacement16,
   bam1PCDoubleDisplacement32,
   bam1Error2
};

static const am_func AMTable1_G6[8] =
{
   am1DisplacementIndexed8,
   am1DisplacementIndexed16,
   am1DisplacementIndexed32,
   am1RegisterIndirectIndexed,
   am1DisplacementIndirectIndexed8,
   am1DisplacementIndirectIndexed16,
   am1DisplacementIndirectIndexed32,
   am1Group7a
};

static const am_func BAMTable1_G6[8] =
{
   bam1DisplacementIndexed8,
   bam1DisplacementIndexed16,
   bam1DisplacementIndexed32,
   bam1RegisterIndirectIndexed,
   bam1DisplacementIndirectIndexed8,
   bam1DisplacementIndirectIndexed16,
   bam1DisplacementIndirectIndexed32,
   bam1Group7a
};

static UINT32 am1Group6(void)
{
   v60.modval2 = OpRead8(v60.modadd + 1);
   return AMTable1_G6[v60.modval2 >> 5]();
}

static UINT32 bam1Group6(void)
{
   v60.modval2 = OpRead8(v60.modadd + 1);
   return BAMTable1_G6[v60.modval2 >> 5]();
}

static UINT32 am1Group7(void)
{
   return AMTable1_G7[v60.modval & 0x1F]();
}

static UINT32 bam1Group7(void)
{
   return BAMTable1_G7[v60.modval & 0x1F]();
}

static const am_func AMTable1[2][8] =
{
   {
      am1Displacement8,
      am1Displacement16,
      am1Displacement32,
      am1RegisterIndirect,
      am1DisplacementIndirect8,
      am1DisplacementIndirect16,
      am1DisplacementIndirect32,
      am1Group7
   },

   {
      am1DoubleDisplacement8,
      am1DoubleDisplacement16,
      am1DoubleDisplacement32,
      am1Register,
      am1Autoincrement,
      am1Autodecrement,
      am1Group6,
      am1Error1
   }
};

static const am_func BAMTable1[2][8] =
{
   {
      bam1Displacement8,
      bam1Displacement16,
      bam1Displacement32,
      bam1RegisterIndirect,
      bam1DisplacementIndirect8,
      bam1DisplacementIndirect16,
      bam1DisplacementIndirect32,
      bam1Group7
   },

   {
      bam1DoubleDisplacement8,
      bam1DoubleDisplacement16,
      bam1DoubleDisplacement32,
      bam1Error6,
      bam1Autoincrement,
      bam1Autodecrement,
      bam1Group6,
      bam1Error1
   }
};
