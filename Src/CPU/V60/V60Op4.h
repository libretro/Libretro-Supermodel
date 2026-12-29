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
 * V60Op4.h
 *
 * Based on original work by Farfetch'd and R. Belmont in MAME. Portions
 * Copyright (c) Farfetch'd and R. Belmont, used under the BSD 3-Clause
 * License: see Docs/README.txt.
 *
 * From Supermodel, ported to it from MAME (src/devices/cpu/v60/op4.hxx).
 */

/*
    FULLY TRUSTED
*/

/* TRUSTED */
static UINT32 opBGT8(void)
{
   NORMALIZEFLAGS();

   if (!((_S ^ _OV) | _Z))
   {
      PC += (INT8)OpRead8(PC + 1);
      return 0;
   }

   return 2;
}

/* TRUSTED */
static UINT32 opBGT16(void)
{
   NORMALIZEFLAGS();

   if (!((_S ^ _OV) | _Z))
   {
      PC += (INT16)OpRead16(PC + 1);
      return 0;
   }

   return 3;
}

/* TRUSTED */
static UINT32 opBGE8(void)
{
   NORMALIZEFLAGS();

   if (!(_S ^ _OV))
   {
      PC += (INT8)OpRead8(PC + 1);
      return 0;
   }

   return 2;
}

/* TRUSTED */
static UINT32 opBGE16(void)
{
   NORMALIZEFLAGS();

   if (!(_S ^ _OV))
   {
      PC += (INT16)OpRead16(PC + 1);
      return 0;
   }

   return 3;
}

/* TRUSTED */
static UINT32 opBLT8(void)
{
   NORMALIZEFLAGS();

   if ((_S ^ _OV))
   {
      PC += (INT8)OpRead8(PC + 1);
      return 0;
   }

   return 2;
}

/* TRUSTED */
static UINT32 opBLT16(void)
{
   NORMALIZEFLAGS();

   if ((_S ^ _OV))
   {
      PC += (INT16)OpRead16(PC + 1);
      return 0;
   }

   return 3;
}

/* TRUSTED */
static UINT32 opBLE8(void)
{
   NORMALIZEFLAGS();

   if (((_S ^ _OV) | _Z))
   {
      PC += (INT8)OpRead8(PC + 1);
      return 0;
   }

   return 2;
}

/* TRUSTED */
static UINT32 opBLE16(void)
{
   NORMALIZEFLAGS();

   if (((_S ^ _OV) | _Z))
   {
      PC += (INT16)OpRead16(PC + 1);
      return 0;
   }

   return 3;
}

/* TRUSTED */
static UINT32 opBH8(void)
{
   if (!(_CY | _Z))
   {
      PC += (INT8)OpRead8(PC + 1);
      return 0;
   }

   return 2;
}

/* TRUSTED */
static UINT32 opBH16(void)
{
   if (!(_CY | _Z))
   {
      PC += (INT16)OpRead16(PC + 1);
      return 0;
   }

   return 3;
}

/* TRUSTED */
static UINT32 opBNH8(void)
{
   if ((_CY | _Z))
   {
      PC += (INT8)OpRead8(PC + 1);
      return 0;
   }

   return 2;
}

/* TRUSTED */
static UINT32 opBNH16(void)
{
   if ((_CY | _Z))
   {
      PC += (INT16)OpRead16(PC + 1);
      return 0;
   }

   return 3;
}

/* TRUSTED */
static UINT32 opBNL8(void)
{
   if (!(_CY))
   {
      PC += (INT8)OpRead8(PC + 1);
      return 0;
   }

   return 2;
}

/* TRUSTED */
static UINT32 opBNL16(void)
{
   if (!(_CY))
   {
      PC += (INT16)OpRead16(PC + 1);
      return 0;
   }

   return 3;
}

/* TRUSTED */
static UINT32 opBL8(void)
{
   if ((_CY))
   {
      PC += (INT8)OpRead8(PC + 1);
      return 0;
   }

   return 2;
}

/* TRUSTED */
static UINT32 opBL16(void)
{
   if ((_CY))
   {
      PC += (INT16)OpRead16(PC + 1);
      return 0;
   }

   return 3;
}

/* TRUSTED */
static UINT32 opBNE8(void)
{
   if (!(_Z))
   {
      PC += (INT8)OpRead8(PC + 1);
      return 0;
   }

   return 2;
}

/* TRUSTED */
static UINT32 opBNE16(void)
{
   if (!(_Z))
   {
      PC += (INT16)OpRead16(PC + 1);
      return 0;
   }

   return 3;
}

/* TRUSTED */
static UINT32 opBE8(void)
{
   if ((_Z))
   {
      PC += (INT8)OpRead8(PC + 1);
      return 0;
   }

   return 2;
}

/* TRUSTED */
static UINT32 opBE16(void)
{
   if ((_Z))
   {
      PC += (INT16)OpRead16(PC + 1);
      return 0;
   }

   return 3;
}

/* TRUSTED */
static UINT32 opBNV8(void)
{
   if (!(_OV))
   {
      PC += (INT8)OpRead8(PC + 1);
      return 0;
   }

   return 2;
}

/* TRUSTED */
static UINT32 opBNV16(void)
{
   if (!(_OV))
   {
      PC += (INT16)OpRead16(PC + 1);
      return 0;
   }

   return 3;
}

/* TRUSTED */
static UINT32 opBV8(void)
{
   if ((_OV))
   {
      PC += (INT8)OpRead8(PC + 1);
      return 0;
   }

   return 2;
}

/* TRUSTED */
static UINT32 opBV16(void)
{
   if ((_OV))
   {
      PC += (INT16)OpRead16(PC + 1);
      return 0;
   }

   return 3;
}

/* TRUSTED */
static UINT32 opBP8(void)
{
   if (!(_S))
   {
      PC += (INT8)OpRead8(PC + 1);
      return 0;
   }

   return 2;
}

/* TRUSTED */
static UINT32 opBP16(void)
{
   if (!(_S))
   {
      PC += (INT16)OpRead16(PC + 1);
      return 0;
   }

   return 3;
}

/* TRUSTED */
static UINT32 opBN8(void)
{
   if ((_S))
   {
      PC += (INT8)OpRead8(PC + 1);
      return 0;
   }

   return 2;
}

/* TRUSTED */
static UINT32 opBN16(void)
{
   if ((_S))
   {
      PC += (INT16)OpRead16(PC + 1);
      return 0;
   }

   return 3;
}

/* TRUSTED */
static UINT32 opBR8(void)
{
   PC += (INT8)OpRead8(PC + 1);
   return 0;
}

/* TRUSTED */
static UINT32 opBR16(void)
{
   PC += (INT16)OpRead16(PC + 1);
   return 0;
}

/* TRUSTED */
static UINT32 opBSR(void)
{
   /* Save Next PC onto the stack */
   SP -= 4;
   write_dword_unaligned(&v60.program, SP, PC + 3);

   /* Jump to subroutine */
   PC += (INT16)OpRead16(PC + 1);
   return 0;
}
