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
 * V60Modes.h
 *
 * Based on original work by Farfetch'd and R. Belmont in MAME. Portions
 * Copyright (c) Farfetch'd and R. Belmont, used under the BSD 3-Clause
 * License: see Docs/README.txt.
 *
 * From Supermodel, ported to it from MAME (src/devices/cpu/v60/am.hxx).
 */

/* NOTE for bit string / field addressing
 * v60.moddim must be passed as 10 for bit string instructions,
 * and as 11 for bit field instructions */

/* Addressing mode functions and tables */
#include "V60Read.h" /* ReadAM */
#include "V60Address.h" /* ReadAMAddress */
#include "V60Write.h" /* WriteAM */

/*
  Input:
  v60.modadd
    v60.moddim

  Output:
    v60.amout
    amLength
*/

static UINT32 ReadAM(void)
{
   v60.modm = v60.modm?1:0;
   v60.modval = OpRead8(v60.modadd);
   return AMTable1[v60.modm][v60.modval >> 5]();
}

static UINT32 BitReadAM(void)
{
   v60.modm = v60.modm?1:0;
   v60.modval = OpRead8(v60.modadd);
   return BAMTable1[v60.modm][v60.modval >> 5]();
}

/*
  Input:
  v60.modadd
    v60.moddim

  Output:
    v60.amout
    v60.amflag
    amLength
*/

static UINT32 ReadAMAddress(void)
{
   v60.modm = v60.modm?1:0;
   v60.modval = OpRead8(v60.modadd);
   return AMTable2[v60.modm][v60.modval >> 5]();
}

static UINT32 BitReadAMAddress(void)
{
   v60.modm = v60.modm?1:0;
   v60.modval = OpRead8(v60.modadd);
   return BAMTable2[v60.modm][v60.modval >> 5]();
}

/*
  Input:
  v60.modadd
    v60.moddim
    v60.modwritevalb / H/W

  Output:
    v60.amout
    amLength
*/

static UINT32 WriteAM(void)
{
   v60.modm = v60.modm?1:0;
   v60.modval = OpRead8(v60.modadd);
   return AMTable3[v60.modm][v60.modval >> 5]();
}
