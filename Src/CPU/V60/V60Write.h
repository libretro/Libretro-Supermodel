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
 * V60Write.h
 *
 * Based on original work by Farfetch'd and R. Belmont in MAME. Portions
 * Copyright (c) Farfetch'd and R. Belmont, used under the BSD 3-Clause
 * License: see Docs/README.txt.
 *
 * From Supermodel, ported to it from MAME (src/devices/cpu/v60/am3.hxx).
 */

/* AM3 Functions (for ReadAM) */

static UINT32 am3Register(void)
{
   switch (v60.moddim)
   {
   case 0:
      SETREG8(v60.reg[v60.modval & 0x1F], v60.modwritevalb);
      break;
   case 1:
      SETREG16(v60.reg[v60.modval & 0x1F], v60.modwritevalh);
      break;
   case 2:
      v60.reg[v60.modval & 0x1F] = v60.modwritevalw;
      break;
   }

   return 1;
}

static UINT32 am3RegisterIndirect(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, v60.reg[v60.modval & 0x1F], v60.modwritevalb);
      break;
   case 1:
      write_word_unaligned(&v60.program, v60.reg[v60.modval & 0x1F], v60.modwritevalh);
      break;
   case 2:
      write_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F], v60.modwritevalw);
      break;
   }

   return 1;
}

static UINT32 am3RegisterIndirectIndexed(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, v60.reg[v60.modval2 & 0x1F] + v60.reg[v60.modval & 0x1F], v60.modwritevalb);
      break;
   case 1:
      write_word_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + v60.reg[v60.modval & 0x1F] * 2, v60.modwritevalh);
      break;
   case 2:
      write_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + v60.reg[v60.modval & 0x1F] * 4, v60.modwritevalw);
      break;
   }

   return 2;
}

static UINT32 am3Autoincrement(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, v60.reg[v60.modval & 0x1F], v60.modwritevalb);
      v60.reg[v60.modval & 0x1F] += 1;
      break;
   case 1:
      write_word_unaligned(&v60.program, v60.reg[v60.modval & 0x1F], v60.modwritevalh);
      v60.reg[v60.modval & 0x1F] += 2;
      break;
   case 2:
      write_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F], v60.modwritevalw);
      v60.reg[v60.modval & 0x1F] += 4;
      break;
   }

   return 1;
}

static UINT32 am3Autodecrement(void)
{
   switch (v60.moddim)
   {
   case 0:
      v60.reg[v60.modval & 0x1F] -= 1;
      write_byte(&v60.program, v60.reg[v60.modval & 0x1F], v60.modwritevalb);
      break;
   case 1:
      v60.reg[v60.modval & 0x1F] -= 2;
      write_word_unaligned(&v60.program, v60.reg[v60.modval & 0x1F], v60.modwritevalh);
      break;
   case 2:
      v60.reg[v60.modval & 0x1F] -= 4;
      write_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F], v60.modwritevalw);
      break;
   }

   return 1;
}

static UINT32 am3Displacement8(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, v60.reg[v60.modval & 0x1F] + (INT8)OpRead8(v60.modadd + 1), v60.modwritevalb);
      break;
   case 1:
      write_word_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT8)OpRead8(v60.modadd + 1), v60.modwritevalh);
      break;
   case 2:
      write_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT8)OpRead8(v60.modadd + 1), v60.modwritevalw);
      break;
   }

   return 2;
}

static UINT32 am3Displacement16(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, v60.reg[v60.modval & 0x1F] + (INT16)OpRead16(v60.modadd + 1), v60.modwritevalb);
      break;
   case 1:
      write_word_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT16)OpRead16(v60.modadd + 1), v60.modwritevalh);
      break;
   case 2:
      write_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT16)OpRead16(v60.modadd + 1), v60.modwritevalw);
      break;
   }

   return 3;
}

static UINT32 am3Displacement32(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, v60.reg[v60.modval & 0x1F] + OpRead32(v60.modadd + 1), v60.modwritevalb);
      break;
   case 1:
      write_word_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + OpRead32(v60.modadd + 1), v60.modwritevalh);
      break;
   case 2:
      write_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + OpRead32(v60.modadd + 1), v60.modwritevalw);
      break;
   }

   return 5;
}

static UINT32 am3DisplacementIndexed8(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT8)OpRead8(v60.modadd + 2) + v60.reg[v60.modval & 0x1F], v60.modwritevalb);
      break;
   case 1:
      write_word_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT8)OpRead8(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 2, v60.modwritevalh);
      break;
   case 2:
      write_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT8)OpRead8(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 4, v60.modwritevalw);
      break;
   }

   return 3;
}

static UINT32 am3DisplacementIndexed16(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT16)OpRead16(v60.modadd + 2) + v60.reg[v60.modval & 0x1F], v60.modwritevalb);
      break;
   case 1:
      write_word_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT16)OpRead16(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 2, v60.modwritevalh);
      break;
   case 2:
      write_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT16)OpRead16(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 4, v60.modwritevalw);
      break;
   }

   return 4;
}

static UINT32 am3DisplacementIndexed32(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, v60.reg[v60.modval2 & 0x1F] + OpRead32(v60.modadd + 2) + v60.reg[v60.modval & 0x1F], v60.modwritevalb);
      break;
   case 1:
      write_word_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + OpRead32(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 2, v60.modwritevalh);
      break;
   case 2:
      write_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + OpRead32(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 4, v60.modwritevalw);
      break;
   }

   return 6;
}

static UINT32 am3PCDisplacement8(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, PC + (INT8)OpRead8(v60.modadd + 1), v60.modwritevalb);
      break;
   case 1:
      write_word_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 1), v60.modwritevalh);
      break;
   case 2:
      write_dword_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 1), v60.modwritevalw);
      break;
   }

   return 2;
}

static UINT32 am3PCDisplacement16(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, PC + (INT16)OpRead16(v60.modadd + 1), v60.modwritevalb);
      break;
   case 1:
      write_word_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 1), v60.modwritevalh);
      break;
   case 2:
      write_dword_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 1), v60.modwritevalw);
      break;
   }

   return 3;
}

static UINT32 am3PCDisplacement32(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, PC + OpRead32(v60.modadd + 1), v60.modwritevalb);
      break;
   case 1:
      write_word_unaligned(&v60.program, PC + OpRead32(v60.modadd + 1), v60.modwritevalh);
      break;
   case 2:
      write_dword_unaligned(&v60.program, PC + OpRead32(v60.modadd + 1), v60.modwritevalw);
      break;
   }

   return 5;
}

static UINT32 am3PCDisplacementIndexed8(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, PC + (INT8)OpRead8(v60.modadd + 2) + v60.reg[v60.modval & 0x1F], v60.modwritevalb);
      break;
   case 1:
      write_word_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 2, v60.modwritevalh);
      break;
   case 2:
      write_dword_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 4, v60.modwritevalw);
      break;
   }

   return 3;
}

static UINT32 am3PCDisplacementIndexed16(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, PC + (INT16)OpRead16(v60.modadd + 2) + v60.reg[v60.modval & 0x1F], v60.modwritevalb);
      break;
   case 1:
      write_word_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 2, v60.modwritevalh);
      break;
   case 2:
      write_dword_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 4, v60.modwritevalw);
      break;
   }

   return 4;
}

static UINT32 am3PCDisplacementIndexed32(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, PC + OpRead32(v60.modadd + 2) + v60.reg[v60.modval & 0x1F], v60.modwritevalb);
      break;
   case 1:
      write_word_unaligned(&v60.program, PC + OpRead32(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 2, v60.modwritevalh);
      break;
   case 2:
      write_dword_unaligned(&v60.program, PC + OpRead32(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 4, v60.modwritevalw);
      break;
   }

   return 6;
}

static UINT32 am3DisplacementIndirect8(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT8)OpRead8(v60.modadd + 1)), v60.modwritevalb);
      break;
   case 1:
      write_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT8)OpRead8(v60.modadd + 1)), v60.modwritevalh);
      break;
   case 2:
      write_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT8)OpRead8(v60.modadd + 1)), v60.modwritevalw);
      break;
   }

   return 2;
}

static UINT32 am3DisplacementIndirect16(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT16)OpRead16(v60.modadd + 1)), v60.modwritevalb);
      break;
   case 1:
      write_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT16)OpRead16(v60.modadd + 1)), v60.modwritevalh);
      break;
   case 2:
      write_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT16)OpRead16(v60.modadd + 1)), v60.modwritevalw);
      break;
   }

   return 3;
}

static UINT32 am3DisplacementIndirect32(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + OpRead32(v60.modadd + 1)), v60.modwritevalb);
      break;
   case 1:
      write_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + OpRead32(v60.modadd + 1)), v60.modwritevalh);
      break;
   case 2:
      write_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + OpRead32(v60.modadd + 1)), v60.modwritevalw);
      break;
   }

   return 5;
}

static UINT32 am3DisplacementIndirectIndexed8(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT8)OpRead8(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F], v60.modwritevalb);
      break;
   case 1:
      write_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT8)OpRead8(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 2, v60.modwritevalh);
      break;
   case 2:
      write_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT8)OpRead8(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 4, v60.modwritevalw);
      break;
   }

   return 3;
}

static UINT32 am3DisplacementIndirectIndexed16(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT16)OpRead16(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F], v60.modwritevalb);
      break;
   case 1:
      write_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT16)OpRead16(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 2, v60.modwritevalh);
      break;
   case 2:
      write_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + (INT16)OpRead16(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 4, v60.modwritevalw);
      break;
   }

   return 4;
}

static UINT32 am3DisplacementIndirectIndexed32(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + OpRead32(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F], v60.modwritevalb);
      break;
   case 1:
      write_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + OpRead32(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 2, v60.modwritevalh);
      break;
   case 2:
      write_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval2 & 0x1F] + OpRead32(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 4, v60.modwritevalw);
      break;
   }

   return 6;
}

static UINT32 am3PCDisplacementIndirect8(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, read_dword_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 1)), v60.modwritevalb);
      break;
   case 1:
      write_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 1)), v60.modwritevalh);
      break;
   case 2:
      write_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 1)), v60.modwritevalw);
      break;
   }

   return 2;
}

static UINT32 am3PCDisplacementIndirect16(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, read_dword_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 1)), v60.modwritevalb);
      break;
   case 1:
      write_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 1)), v60.modwritevalh);
      break;
   case 2:
      write_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 1)), v60.modwritevalw);
      break;
   }

   return 3;
}

static UINT32 am3PCDisplacementIndirect32(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, read_dword_unaligned(&v60.program, PC + OpRead32(v60.modadd + 1)), v60.modwritevalb);
      break;
   case 1:
      write_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + OpRead32(v60.modadd + 1)), v60.modwritevalh);
      break;
   case 2:
      write_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + OpRead32(v60.modadd + 1)), v60.modwritevalw);
      break;
   }

   return 5;
}

static UINT32 am3PCDisplacementIndirectIndexed8(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, read_dword_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F], v60.modwritevalb);
      break;
   case 1:
      write_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 2, v60.modwritevalh);
      break;
   case 2:
      write_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 4, v60.modwritevalw);
      break;
   }

   return 3;
}

static UINT32 am3PCDisplacementIndirectIndexed16(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, read_dword_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F], v60.modwritevalb);
      break;
   case 1:
      write_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 2, v60.modwritevalh);
      break;
   case 2:
      write_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 4, v60.modwritevalw);
      break;
   }

   return 4;
}

static UINT32 am3PCDisplacementIndirectIndexed32(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, read_dword_unaligned(&v60.program, PC + OpRead32(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F], v60.modwritevalb);
      break;
   case 1:
      write_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + OpRead32(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 2, v60.modwritevalh);
      break;
   case 2:
      write_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + OpRead32(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 4, v60.modwritevalw);
      break;
   }

   return 6;
}

static UINT32 am3DoubleDisplacement8(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT8)OpRead8(v60.modadd + 1)) + (INT8)OpRead8(v60.modadd + 2), v60.modwritevalb);
      break;
   case 1:
      write_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT8)OpRead8(v60.modadd + 1)) + (INT8)OpRead8(v60.modadd + 2), v60.modwritevalh);
      break;
   case 2:
      write_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT8)OpRead8(v60.modadd + 1)) + (INT8)OpRead8(v60.modadd + 2), v60.modwritevalw);
      break;
   }

   return 3;
}

static UINT32 am3DoubleDisplacement16(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT16)OpRead16(v60.modadd + 1)) + (INT16)OpRead16(v60.modadd + 3), v60.modwritevalb);
      break;
   case 1:
      write_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT16)OpRead16(v60.modadd + 1)) + (INT16)OpRead16(v60.modadd + 3), v60.modwritevalh);
      break;
   case 2:
      write_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + (INT16)OpRead16(v60.modadd + 1)) + (INT16)OpRead16(v60.modadd + 3), v60.modwritevalw);
      break;
   }

   return 5;
}

static UINT32 am3DoubleDisplacement32(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + OpRead32(v60.modadd + 1)) + OpRead32(v60.modadd + 5), v60.modwritevalb);
      break;
   case 1:
      write_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + OpRead32(v60.modadd + 1)) + OpRead32(v60.modadd + 5), v60.modwritevalh);
      break;
   case 2:
      write_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, v60.reg[v60.modval & 0x1F] + OpRead32(v60.modadd + 1)) + OpRead32(v60.modadd + 5), v60.modwritevalw);
      break;
   }

   return 9;
}

static UINT32 am3PCDoubleDisplacement8(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, read_dword_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 1)) + (INT8)OpRead8(v60.modadd + 2), v60.modwritevalb);
      break;
   case 1:
      write_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 1)) + (INT8)OpRead8(v60.modadd + 2), v60.modwritevalh);
      break;
   case 2:
      write_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + (INT8)OpRead8(v60.modadd + 1)) + (INT8)OpRead8(v60.modadd + 2), v60.modwritevalw);
      break;
   }

   return 3;
}

static UINT32 am3PCDoubleDisplacement16(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, read_dword_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 1)) + (INT16)OpRead16(v60.modadd + 3), v60.modwritevalb);
      break;
   case 1:
      write_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 1)) + (INT16)OpRead16(v60.modadd + 3), v60.modwritevalh);
      break;
   case 2:
      write_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + (INT16)OpRead16(v60.modadd + 1)) + (INT16)OpRead16(v60.modadd + 3), v60.modwritevalw);
      break;
   }

   return 5;
}

static UINT32 am3PCDoubleDisplacement32(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, read_dword_unaligned(&v60.program, PC + OpRead32(v60.modadd + 1)) + OpRead32(v60.modadd + 5), v60.modwritevalb);
      break;
   case 1:
      write_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + OpRead32(v60.modadd + 1)) + OpRead32(v60.modadd + 5), v60.modwritevalh);
      break;
   case 2:
      write_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, PC + OpRead32(v60.modadd + 1)) + OpRead32(v60.modadd + 5), v60.modwritevalw);
      break;
   }

   return 9;
}

static UINT32 am3DirectAddress(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, OpRead32(v60.modadd + 1), v60.modwritevalb);
      break;
   case 1:
      write_word_unaligned(&v60.program, OpRead32(v60.modadd + 1), v60.modwritevalh);
      break;
   case 2:
      write_dword_unaligned(&v60.program, OpRead32(v60.modadd + 1), v60.modwritevalw);
      break;
   }

   return 5;
}

static UINT32 am3DirectAddressIndexed(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, OpRead32(v60.modadd + 2) + v60.reg[v60.modval & 0x1F], v60.modwritevalb);
      break;
   case 1:
      write_word_unaligned(&v60.program, OpRead32(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 2, v60.modwritevalh);
      break;
   case 2:
      write_dword_unaligned(&v60.program, OpRead32(v60.modadd + 2) + v60.reg[v60.modval & 0x1F] * 4, v60.modwritevalw);
      break;
   }

   return 6;
}

static UINT32 am3DirectAddressDeferred(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, read_dword_unaligned(&v60.program, OpRead32(v60.modadd + 1)), v60.modwritevalb);
      break;
   case 1:
      write_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, OpRead32(v60.modadd + 1)), v60.modwritevalh);
      break;
   case 2:
      write_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, OpRead32(v60.modadd + 1)), v60.modwritevalw);
      break;
   }

   return 5;
}

static UINT32 am3DirectAddressDeferredIndexed(void)
{
   switch (v60.moddim)
   {
   case 0:
      write_byte(&v60.program, read_dword_unaligned(&v60.program, OpRead32(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F], v60.modwritevalb);
      break;
   /* Supermodel fix: the index is scaled by the data size, as in every other
    * indexed mode (MAME doesn't scale it here) */
   case 1:
      write_word_unaligned(&v60.program, read_dword_unaligned(&v60.program, OpRead32(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 2, v60.modwritevalh);
      break;
   case 2:
      write_dword_unaligned(&v60.program, read_dword_unaligned(&v60.program, OpRead32(v60.modadd + 2)) + v60.reg[v60.modval & 0x1F] * 4, v60.modwritevalw);
      break;
   }

   return 6;
}

static UINT32 am3Immediate(void)
{
   fatalerror("CPU - AM3 - IMM (PC=%06x)\n", PC);
   return 0;
}

static UINT32 am3ImmediateQuick(void)
{
   fatalerror("CPU - AM3 - IMMQ (PC=%06x)\n", PC);
   return 0;
}

/* AM3 Tables (for ReadAMAddress) */

static UINT32 am3Error1(void)
{
   fatalerror("CPU - AM3 - 1 (PC=%06x)\n", PC);
   return 0;
}

static UINT32 am3Error2(void)
{
   fatalerror("CPU - AM3 - 2 (PC=%06x)\n", PC);
   return 0;
}

static UINT32 am3Error4(void)
{
   fatalerror("CPU - AM3 - 4 (PC=%06x)\n", PC);
   return 0;
}

static UINT32 am3Error5(void)
{
   fatalerror("CPU - AM3 - 5 (PC=%06x)\n", PC);
   return 0;
}

static const am_func AMTable3_G7a[16] =
{
   am3PCDisplacementIndexed8,
   am3PCDisplacementIndexed16,
   am3PCDisplacementIndexed32,
   am3DirectAddressIndexed,
   am3Error5,
   am3Error5,
   am3Error5,
   am3Error5,
   am3PCDisplacementIndirectIndexed8,
   am3PCDisplacementIndirectIndexed16,
   am3PCDisplacementIndirectIndexed32,
   am3DirectAddressDeferredIndexed,
   am3Error5,
   am3Error5,
   am3Error5,
   am3Error5
};

static UINT32 am3Group7a(void)
{
   if (!(v60.modval2 & 0x10))
      return am3Error4();

   return AMTable3_G7a[v60.modval2 & 0xF]();
}

static const am_func AMTable3_G7[32] =
{
   am3ImmediateQuick,
   am3ImmediateQuick,
   am3ImmediateQuick,
   am3ImmediateQuick,
   am3ImmediateQuick,
   am3ImmediateQuick,
   am3ImmediateQuick,
   am3ImmediateQuick,
   am3ImmediateQuick,
   am3ImmediateQuick,
   am3ImmediateQuick,
   am3ImmediateQuick,
   am3ImmediateQuick,
   am3ImmediateQuick,
   am3ImmediateQuick,
   am3ImmediateQuick,
   am3PCDisplacement8,
   am3PCDisplacement16,
   am3PCDisplacement32,
   am3DirectAddress,
   am3Immediate,
   am3Error2,
   am3Error2,
   am3Error2,
   am3PCDisplacementIndirect8,
   am3PCDisplacementIndirect16,
   am3PCDisplacementIndirect32,
   am3DirectAddressDeferred,
   am3PCDoubleDisplacement8,
   am3PCDoubleDisplacement16,
   am3PCDoubleDisplacement32,
   am3Error2
};

static const am_func AMTable3_G6[8] =
{
   am3DisplacementIndexed8,
   am3DisplacementIndexed16,
   am3DisplacementIndexed32,
   am3RegisterIndirectIndexed,
   am3DisplacementIndirectIndexed8,
   am3DisplacementIndirectIndexed16,
   am3DisplacementIndirectIndexed32,
   am3Group7a
};

static UINT32 am3Group6(void)
{
   v60.modval2 = OpRead8(v60.modadd + 1);
   return AMTable3_G6[v60.modval2 >> 5]();
}

static UINT32 am3Group7(void)
{
   return AMTable3_G7[v60.modval & 0x1F]();
}

static const am_func AMTable3[2][8] =
{
   {
      am3Displacement8,
      am3Displacement16,
      am3Displacement32,
      am3RegisterIndirect,
      am3DisplacementIndirect8,
      am3DisplacementIndirect16,
      am3DisplacementIndirect32,
      am3Group7
   },

   {
      am3DoubleDisplacement8,
      am3DoubleDisplacement16,
      am3DoubleDisplacement32,
      am3Register,
      am3Autoincrement,
      am3Autodecrement,
      am3Group6,
      am3Error1
   }
};
