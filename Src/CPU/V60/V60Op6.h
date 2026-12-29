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
 * V60Op6.h
 *
 * Based on original work by Farfetch'd and R. Belmont in MAME. Portions
 * Copyright (c) Farfetch'd and R. Belmont, used under the BSD 3-Clause
 * License: see Docs/README.txt.
 *
 * From Supermodel, ported to it from MAME (src/devices/cpu/v60/op6.hxx).
 */

/*
    FULLY TRUSTED
*/

static UINT32 opTB(int reg) /* TRUSTED */
{
   if (v60.reg[reg] == 0)
   {
      PC += (INT16)OpRead16(PC + 2);
      return 0;
   }

   return 4;
}

static UINT32 opDBGT(int reg) /* TRUSTED */
{
   v60.reg[reg]--;

   NORMALIZEFLAGS();
   if ((v60.reg[reg] != 0) && !((_S ^ _OV) | _Z))
   {
      PC += (INT16)OpRead16(PC + 2);
      return 0;
   }

   return 4;
}

static UINT32 opDBLE(int reg) /* TRUSTED */
{
   v60.reg[reg]--;

   NORMALIZEFLAGS();
   if ((v60.reg[reg] != 0) && ((_S ^ _OV) | _Z))
   {
      PC += (INT16)OpRead16(PC + 2);
      return 0;
   }

   return 4;
}

static UINT32 opDBGE(int reg) /* TRUSTED */
{
   v60.reg[reg]--;

   NORMALIZEFLAGS();
   if ((v60.reg[reg] != 0) && !(_S ^ _OV))
   {
      PC += (INT16)OpRead16(PC + 2);
      return 0;
   }

   return 4;
}

static UINT32 opDBLT(int reg) /* TRUSTED */
{
   v60.reg[reg]--;

   NORMALIZEFLAGS();
   if ((v60.reg[reg] != 0) && (_S ^ _OV))
   {
      PC += (INT16)OpRead16(PC + 2);
      return 0;
   }

   return 4;
}

static UINT32 opDBH(int reg) /* TRUSTED */
{
   v60.reg[reg]--;

   if ((v60.reg[reg] != 0) && !(_CY | _Z))
   {
      PC += (INT16)OpRead16(PC + 2);
      return 0;
   }

   return 4;
}

static UINT32 opDBNH(int reg) /* TRUSTED */
{
   v60.reg[reg]--;

   if ((v60.reg[reg] != 0) && (_CY | _Z))
   {
      PC += (INT16)OpRead16(PC + 2);
      return 0;
   }

   return 4;
}

static UINT32 opDBL(int reg) /* TRUSTED */
{
   v60.reg[reg]--;

   if ((v60.reg[reg] != 0) && (_CY))
   {
      PC += (INT16)OpRead16(PC + 2);
      return 0;
   }

   return 4;
}

static UINT32 opDBNL(int reg) /* TRUSTED */
{
   v60.reg[reg]--;

   if ((v60.reg[reg] != 0) && !(_CY))
   {
      PC += (INT16)OpRead16(PC + 2);
      return 0;
   }

   return 4;
}

static UINT32 opDBE(int reg) /* TRUSTED */
{
   v60.reg[reg]--;

   if ((v60.reg[reg] != 0) && (_Z))
   {
      PC += (INT16)OpRead16(PC + 2);
      return 0;
   }

   return 4;
}

static UINT32 opDBNE(int reg) /* TRUSTED */
{
   v60.reg[reg]--;

   if ((v60.reg[reg] != 0) && !(_Z))
   {
      PC += (INT16)OpRead16(PC + 2);
      return 0;
   }

   return 4;
}

static UINT32 opDBV(int reg) /* TRUSTED */
{
   v60.reg[reg]--;

   if ((v60.reg[reg] != 0) && (_OV))
   {
      PC += (INT16)OpRead16(PC + 2);
      return 0;
   }

   return 4;
}

static UINT32 opDBNV(int reg) /* TRUSTED */
{
   v60.reg[reg]--;

   if ((v60.reg[reg] != 0) && !(_OV))
   {
      PC += (INT16)OpRead16(PC + 2);
      return 0;
   }

   return 4;
}

static UINT32 opDBN(int reg) /* TRUSTED */
{
   v60.reg[reg]--;

   if ((v60.reg[reg] != 0) && (_S))
   {
      PC += (INT16)OpRead16(PC + 2);
      return 0;
   }

   return 4;
}

static UINT32 opDBP(int reg) /* TRUSTED */
{
   v60.reg[reg]--;

   if ((v60.reg[reg] != 0) && !(_S))
   {
      PC += (INT16)OpRead16(PC + 2);
      return 0;
   }

   return 4;
}

static UINT32 opDBR(int reg) /* TRUSTED */
{
   v60.reg[reg]--;

   if (v60.reg[reg] != 0)
   {
      PC += (INT16)OpRead16(PC + 2);
      return 0;
   }

   return 4;
}

static const op6_func OpC6Table[8] = /* TRUSTED */
{
   opDBV,
   opDBL,
   opDBE,
   opDBNH,
   opDBN,
   opDBR,
   opDBLT,
   opDBLE
};

static const op6_func OpC7Table[8] = /* TRUSTED */
{
   opDBNV,
   opDBNL,
   opDBNE,
   opDBH,
   opDBP,
   opTB,
   opDBGE,
   opDBGT
};

/* TRUSTED */
static UINT32 opC6(void)
{
   UINT8 appb = OpRead8(PC + 1);
   return OpC6Table[appb >> 5](appb & 0x1f);
}

/* TRUSTED */
static UINT32 opC7(void)
{
   UINT8 appb = OpRead8(PC + 1);
   return OpC7Table[appb >> 5](appb & 0x1f);
}
